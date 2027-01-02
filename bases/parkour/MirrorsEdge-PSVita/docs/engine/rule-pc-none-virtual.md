---
title: A virtual call through a missing PC receiver still has a return type
kind: rule
scope: engine
status: host-proven
commits: [4dce06e1]
files: [src/core/vm.cpp, src/core/vm.h, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
With the street officer and crowd actions enabled, a full Flight run failed on frame 14758
in TdAimBot.GetTargetViewpointLocation at bytecode offset 102. The Avenue checkpoint alone
did not reproduce the failure.

## Cause
Target was None. The v536 context carries a PC result width, and the virtual call carries
a name. The interpreter recognized a reflected field or final function but had no return
type for the virtual call. Its scalar fallback rejected a 12-byte Vector.

## Change
For a direct object variable, look up the virtual function on the variable's declared class.
Use its reflected return property to clear the host result. Preserve the Accessed None warning,
the existing expression walker and the failure for an unknown result size.

## Why it is safe
Only a missing receiver on PC bytecode reaches this lookup. A nested expression may leave
an unrelated property in the interpreter, so the lookup requires a direct variable operand.
The normal typed path handles destruction and host width. Blindly clearing the serialized
byte count would be unsafe for ownership-bearing types and widened pointers.

## Proof
GOG 41238 at 0x0114c016?0x0114c054 reads the skip and result width as separate words and
calls MSVCR80 memset through 0x01311002 when the result address exists. In the packaged
function the context at offset 81 reads a local Target, skips 11 bytes and clears 12.
The call at 91 is GetViewpointLocation. Test
`me_sp01_kismet_ai_flight_street_none_viewpoint` evaluates that exact expression with an
empty Target, a nonzero result and a fourth float as a guard. Before the fix the test raised
the same untyped result failure at 102. The full route with the fix reaches Plaza at frame
16692, ending at 16707 with zero script errors.

## Limits and reuse
This covers a declared object variable and a named virtual function. Dynamic receivers
without a reliable declared class still use the previous fallback. The console-format
bytecode already supplies its own field metadata.
