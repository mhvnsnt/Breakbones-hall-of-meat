#pragma once

// Apple libc++ uses explicit builtins in the float overloads even with
// -fno-builtin-fmaxf etc. Use the same libSystem functions as the C callers.
// In particular an explicit std::fma must still round once. Limit the
// redirects to <cmath> in this opt-in offline build.
extern "C" float fmaxf(float, float), fminf(float, float), fmaf(float, float, float);
#define __builtin_fmaxf(x, y) ::fmaxf(x, y)
#define __builtin_fminf(x, y) ::fminf(x, y)
#define __builtin_fmaf(x, y, z) ::fmaf(x, y, z)
#include <cmath>
#undef __builtin_fmaxf
#undef __builtin_fminf
#undef __builtin_fmaf
