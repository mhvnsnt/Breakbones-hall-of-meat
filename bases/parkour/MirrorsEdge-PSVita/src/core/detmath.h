// Deterministic float math for the host and the Vita.
//
// The host (Apple clang, arm64) and the Vita (GCC, ARMv7 VFP) have different
// libm implementations: sinf/cosf/atan2f/powf and fmodf can differ in the last
// bit, and an FMA-contracted dot product can differ from the same expression
// evaluated with separate multiplies and adds. Every float the game's movement,
// collision, Kismet and script math observes must be identical on both, so the
// runtime uses these implementations instead of libm. They are plain IEEE-754
// double arithmetic (correctly rounded on both targets, no FMA when the build
// sets -ffp-contract=off) with fixed polynomial coefficients, then one final
// conversion to float. No call here reaches libm.
//
// configure_fp() clears the flush-to-zero and default-NaN bits and selects
// round-to-nearest, so denormals are preserved on both platforms. The scenario
// calls it before the first tick; fp_control() returns the register for logs.
#pragma once

#include <cstdint>

#if defined(AMR_INLINE_SQRT) && !defined(AMR_DETMATH_STDLIB)
#include <cmath>
#endif

#ifdef AMR_DETMATH_STDLIB
// Measurement-only baseline: forward to the platform libm and let the
// compiler contract as it did before the determinism work. Never use this for
// a run that compares the host and the Vita.
#include <cmath>
#endif

namespace amr {
namespace detmath {

// What rsqrtss answers on the processor of the PC recordings, an AMD Ryzen 7 5800X. The instruction has 12 good bits and
// gives other ones on an Intel processor, so the PC build takes this table too.
float inverse_sqrt_estimate(float x);

// 1/sqrt(x) as the compiler of the PC game writes it: the estimate and one Newton step, 1 or 2 last places from the root.
inline float refined_inverse_sqrt(float x) {
    const float root = inverse_sqrt_estimate(x);
    return (3.f - ((root * x) * root)) * (root * .5f);
}

#ifdef AMR_DETMATH_STDLIB
inline float sqrt(float x) { return std::sqrt(x); }
inline double sqrt(double x) { return std::sqrt(x); }
inline float sin(float x) { return std::sin(x); }
inline float cos(float x) { return std::cos(x); }
inline double sin_double(double x) { return std::sin(x); }
inline float tan(float x) { return std::tan(x); }
inline float asin(float x) { return std::asin(x); }
inline float acos(float x) { return std::acos(x); }
inline float atan(float x) { return std::atan(x); }
inline float atan2(float y, float x) { return std::atan2(y, x); }
inline double atan2(double y, double x) { return std::atan2(y, x); }
inline float exp(float x) { return std::exp(x); }
inline float log(float x) { return std::log(x); }
inline float pow(float x, float y) { return std::pow(x, y); }
inline double pow_double(double x, double y) { return std::pow(x, y); }
inline float fmod(float x, float y) { return std::fmod(x, y); }
inline uint64_t configure_fp() { return 0; }
inline uint64_t fp_control() { return 0; }
#else
#ifdef AMR_INLINE_SQRT
// The definition of detmath.cpp, where the caller can see it.
inline float sqrt(float x) { return std::sqrt(x); }
inline double sqrt(double x) { return std::sqrt(x); }
#else
float sqrt(float x);
double sqrt(double x);
#endif
float sin(float x);
float cos(float x);
// For tables that are filled once. Not an overload: a caller with a double must not get it by accident.
double sin_double(double x);
float tan(float x);
float asin(float x);
float acos(float x);
float atan(float x);
float atan2(float y, float x);
double atan2(double y, double x);
float exp(float x);
float log(float x);
float pow(float x, float y);
double pow_double(double x, double y);
float fmod(float x, float y);

// Returns the FP control register after forcing FZ=0, DN=0 and round-to-
// nearest. AArch64 writes FPCR, ARM writes FPSCR; other targets are untouched.
uint64_t configure_fp();
uint64_t fp_control();
#endif  // AMR_DETMATH_STDLIB

}  // namespace detmath
}  // namespace amr
