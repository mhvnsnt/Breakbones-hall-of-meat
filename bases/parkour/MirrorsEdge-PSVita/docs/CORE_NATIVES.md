# Core.Object natives

The remaining Core.Object natives that the game's bytecode calls, reimplemented
from the arithmetic in the game's recompiled bodies (`SUB_*` in
`mac-run/alice-mac/generated/default/alice_recomp.*.cpp`). Parameter lists come
from `tests/golden/native_inventory.csv`; reach counts from
`tests/golden/compat_matrix.csv`. Behaviour that could not be read from code
(constants living in the game's `.rdata`) is called out in
`docs/KNOWN_DIVERGENCES.md`.

Unit tests live in `tests/unit/test_natives_core.cpp` and call each native the
way the VM does (parameter buffer on a synthetic function, plus assembled
bytecode for `GetFuncName`). `IsInState` already existed; `bTestStateStack` now also walks the
pushed-state stack created by `PushState` (covered by `nc_push_pop_state`).

| Native | Recompiled | Behaviour | Edge cases | Test | Status |
|---|---|---|---|---|---|
| VSize2D | SUB_822EC830 | `sqrt(X*X + Y*Y)`, Z ignored | zero vector -> 0 | nc_vsize2d | complete |
| VSizeSq2D | SUB_822EC948 | `X*X + Y*Y`, Z ignored | - | nc_vsizesq2d | complete |
| Acos | SUB_822E9780 | `acos(clamp(A,-1,1))` | +-1 and outside clamp | nc_acos | complete |
| Atan2 | SUB_822E9938 | `atan2(A,B)` (A is the numerator) | (0,0) -> 0 | nc_atan2 | complete |
| Normalize | SUB_822EE728 | FRotator normalize: each axis wrapped into [-32768,32767] | 40000 -> -25536 | nc_normalize | complete |
| NormalizeRotAxis | SUB_822EEEE8 | low 16 bits, then >32767 subtracts 65536 | 32768 -> -32768 | nc_normalize_rot_axis | complete |
| VLerp | SUB_822ECAE8 | `A + (B-A)*Alpha` per component | float maths | nc_vlerp | complete |
| RLerp | SUB_822EE7C0 | `A + trunc((B-A)*Alpha)`; shortest path wraps the delta only | result is not wrapped again: 60000+6536 = 66536 | nc_rlerp | complete |
| FInterpTo | SUB_822EA478 | stepping interpolation: `A + clamp(DeltaTime*Speed,0,1)*(B-A)` | dt=0 -> Current; speed<=0 -> Target; |d| below epsilon -> Target | nc_finterp_to | complete |
| FInterpEaseInOut | SUB_822EA360 | blend `0.5*pow(2a,Exp)` below 0.5, `1-0.5*pow(2(1-a),Exp)` above | a=0.25 Exp=2 -> 0.125 | nc_finterp_ease_in_out | complete |
| FCubicInterp | SUB_822EA1D0 | standard cubic Hermite: `(2t3-3t2+1)P0 + (t3-2t2+t)T0 + (-2t3+3t2)P1 + (t3-t2)T1` | endpoint exactness | nc_fcubic_interp | complete |
| RInterpTo | SUB_822EED68 | per-axis stepping with wrapped delta; constant-speed mode clamps each axis to +-trunc(dt*speed) | dt=0 -> Current; speed<=0 -> Target; alpha truncating to 0 -> Target (not Current) | nc_rinterp_to | complete |
| QuatToRotator | SUB_822F0500 | builds the quat matrix, then pitch/yaw from the X axis and roll from the Y axis, rounded with 65536/2pi | identity -> 0,0,0; 90 deg yaw -> 16384 | nc_quat_to_rotator | complete |
| QuatRotateVector | SUB_822EFF10 | `v*(w*w-|xyz|^2) + 2(q.v)q + 2w(q x v)` (assumes unit quat) | 180 deg about Z flips X | nc_quat_rotate_vector | complete |
| MakeRotationMatrix | SUB_822EF8E0 | rotation matrix from the rotator axes, translation 0, row3 = (0,0,0,1) | yaw 90 rows (0,1,0)/(-1,0,0) | nc_make_rotation_matrix | complete |
| MakeRotationTranslationMatrix | SUB_822EF830 | same matrix with row3 = Translation | translation lands at M[3][0..2] | nc_make_rotation_translation_matrix | complete |
| Multiply_MatrixMatrix | SUB_822EF218 | row-major matrix product, sum over k | yaw90*yaw90 = yaw180 | nc_multiply_matrix_matrix | complete |
| TransformVector | SUB_822EF3A8 | row-vector transform `A*M + M[3]` | translation is added | nc_transform_vector | complete |
| TransformVectorByRotation | SUB_822F59A0 | build rotation matrix, transpose when bInverse, then `A*M` | inverse flips Y for yaw 90 | nc_transform_vector_by_rotation | complete |
| PointDistToLine | SUB_822EA8E0 | normalize Line, project (Point-Origin), return distance from Point to the projection, write the projection | zero Line -> closest is Origin | nc_point_dist_to_line | complete |
| GetFuncName | SUB_822F5530 | name of the calling frame's function | host call returns the native itself | nc_get_func_name | partial: caller frames are our Frame::node |
| PathName | SUB_822F5858 | `Outer...Name`, "None" for None | None -> "None" | nc_path_name | complete |
| GetEnum | SUB_822F4BD8 | enum value name for index I, guarded by type and range | out of range / None -> None | nc_get_enum | complete |
| ToHex | SUB_822E8608 | `Printf("%08X", A)` | -1 -> FFFFFFFF | nc_to_hex | complete |
| ParseStringIntoArray | SUB_822F2B80 | split on every delimiter occurrence (empty delimiter means a space), cull drops trailing empties only | "a,b,,c," keeps the interior empty | nc_parse_string_into_array | complete |
| DynamicLoadObject | SUB_822F4CE8 | linker lookup of the path, then class check; logs every request | missing/class mismatch -> None | nc_dynamic_load_object | partial: no on-demand package loading |
| FindObject | SUB_822F51E8 | exact path lookup with optional class check; logs misses | missing -> None | nc_find_object | partial: exact dotted paths only |
| Localize | SUB_822F32C0 | returns `<?int?Section.Key?>` and logs; the .int store is not read | empty section/key stay empty | nc_localize | partial: no localization resources |
| SaveConfig | SUB_822F4748 | logs; no INI write | - | nc_disabled_engine_natives_log | partial: no config cache |
| StaticSaveConfig | SUB_822F4758 | logs; no INI write | - | nc_disabled_engine_natives_log | partial: no config cache |
| ScriptTrace | SUB_822F4508 | logs a placeholder; the engine prints a script call stack | - | nc_disabled_engine_natives_log | partial: no call stack retained |
| IsUTracing | SUB_822F5710 | false, and logs that tracing is disabled | always false | nc_disabled_engine_natives_log | complete (shipping build) |
| SetUTracing | SUB_822F5680 | logs that tracing is disabled | - | nc_disabled_engine_natives_log | complete (shipping build) |
| IsPendingKill | SUB_822F5958 | tests the PendingKill object flag | clear flag -> false | nc_is_pending_kill | complete |
| EqualEqual_InterfaceInterface | SUB_822F2F78 | equal Object pointers; when both are None, compare the interface pointer | same object ignores Interface | nc_interface_compare | complete |
| NotEqual_InterfaceInterface | SUB_822F3060 | negation of the above | - | nc_interface_compare | complete |
| PushState | SUB_822F4188 | refuse duplicates/current, PausedState, push (state, code), switch, PushedState, jump to NewLabel or Begin | duplicate push is refused and logged | nc_push_pop_state | complete |
| PopState | SUB_822F4458 | PoppedState per level, restore (state, code), ContinuedState; bPopAll drains all | empty stack logs and does nothing | nc_push_pop_state | complete |
| DumpStateStack | SUB_822F4508 | logs the current state and every pushed entry | - | nc_push_pop_state | complete |
