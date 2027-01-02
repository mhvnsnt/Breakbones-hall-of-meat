#!/usr/bin/env python3
"""Write src/core/inverse_sqrt_table.h: what rsqrtss answers on the processor of the PC recordings.

    gcc -O2 -msse2 tools/inverse_sqrt_table.c -o rsqrt && ./rsqrt > rsqrt.tsv     # on that processor
    python tools/inverse_sqrt_table.py rsqrt.tsv > src/core/inverse_sqrt_table.h

A row of the list is a run of inputs with one answer: first and last input, answer, all as bits. An AMD Ryzen 7 5800X
has 8,192 equal steps from 1 to 4 and answers of 12 bits. Another exponent only moves the exponent of the answer.
A list with another shape is refused: src/core/detmath.cpp then needs another index."""
import sys

FIRST, STEP, STEPS = 0x3F800000, 0x800, 8192


def table(lines):
    out, at = [], FIRST
    for line in lines:
        if not line.strip() or line.startswith("#"):
            continue
        first, last, answer = (int(cell, 16) for cell in line.split())
        if first != at or (last + 1 - FIRST) % STEP or answer & (STEP - 1) or not 0x3F000000 <= answer < 0x3F800000:
            raise ValueError("not the shape of the reference processor: " + line.strip())
        out += [(answer - 0x3F000000) // STEP] * ((last + 1 - first) // STEP)
        at = last + 1
    if len(out) != STEPS:
        raise ValueError(f"{len(out)} steps, not {STEPS}")
    return out


def main(path):
    with open(path, encoding="utf-8") as file:
        values = table(file)
    print("// Made by tools/inverse_sqrt_table.py from a list measured on an AMD Ryzen 7 5800X. Do not edit.")
    print("#pragma once\n\n#include <cstdint>\n\nnamespace amr {\nnamespace detmath {\n")
    print("// From 1 to 4 in equal steps, the 12 bits of each answer of rsqrtss after 0x3f000000.")
    print(f"constexpr uint16_t kInverseRoots[{STEPS}] = {{")
    for i in range(0, STEPS, 20):
        print("".join(f"{v}," for v in values[i:i + 20]))
    print("};\n\n}  // namespace detmath\n}  // namespace amr")


if __name__ == "__main__":
    main(sys.argv[1])
