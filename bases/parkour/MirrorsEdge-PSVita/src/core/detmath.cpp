// Deterministic float math (detmath.h). See the header for why this exists.
#include "detmath.h"
#include "inverse_sqrt_table.h"

#include <cstdint>
#include <cstring>

#ifndef AMR_DETMATH_STDLIB

#include <cmath>
#include <cstring>
#include <limits>

namespace amr {
namespace detmath {
namespace {

constexpr double kPi = 3.14159265358979323846264338327950288;
constexpr double kHalfPi = 1.57079632679489661923132169163975144;
constexpr double kTwoPi = 6.28318530717958647692528676655900577;
constexpr double kTwoOverPi = 0.636619772367581343075535053490057448;
// Cody-Waite split of pi/2: the high part keeps 33 significant bits so
// (int64)q * hi is exact for |q| < 2^24 on both targets.
constexpr double kHalfPiHi = 1.57079632673412561417;
constexpr double kHalfPiLo = 6.07710050650619224932e-11;
constexpr double kLn2 = 0.693147180559945309417232121458176568;
constexpr double kSqrt2 = 1.41421356237309504880168872420969808;
constexpr double kSqrt3 = 1.73205080756887729352744634150587237;
constexpr double kTanPiOver12 = 0.267949192431122706472553658494127633;
constexpr double kNaNF = std::numeric_limits<float>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

bool is_nan(double x) { return x != x; }

double fmod_d(double x, double y);

uint64_t bits_of(double x) {
    uint64_t u = 0;
    std::memcpy(&u, &x, sizeof u);
    return u;
}

double from_bits(uint64_t u) {
    double x = 0.0;
    std::memcpy(&x, &u, sizeof x);
    return x;
}

// 2^e as a double, including the subnormal range (e >= -1074).
double pow2i(int e) {
    if (e > 1023) return kInf;
    if (e < -1074) return 0.0;
    if (e >= -1022) return from_bits(uint64_t(e + 1023) << 52);
    return from_bits(uint64_t(1) << (e + 1074));
}

double floor_d(double x) {
    if (!(x > -4503599627370496.0 && x < 4503599627370496.0)) return x;
    const double t = double(int64_t(x));
    return t > x ? t - 1.0 : t;
}

// sin and cos of the same reduced argument. The caller's range reduction is
// folded into the quadrant: sin(x) = sin(r + q*pi/2).
void sin_cos_d(double x, double* sin_out, double* cos_out) {
    if (is_nan(x) || x == kInf || x == -kInf) {
        *sin_out = kNaN;
        *cos_out = kNaN;
        return;
    }
    double ax = x < 0.0 ? -x : x;
    double qd;
    double r;
    if (ax < 1.0e7) {
        qd = x * kTwoOverPi;
        const int64_t q = int64_t(qd >= 0.0 ? qd + 0.5 : qd - 0.5);
        r = (x - double(q) * kHalfPiHi) - double(q) * kHalfPiLo;
        const int qi = int(q & 3);
        const double r2 = r * r;
        const double s = r + r * r2 *
                                 (-1.0 / 6.0 +
                                  r2 * (1.0 / 120.0 +
                                        r2 * (-1.0 / 5040.0 +
                                              r2 * (1.0 / 362880.0 +
                                                    r2 * (-1.0 / 39916800.0 +
                                                          r2 * (1.0 / 6227020800.0))))));
        const double c = 1.0 + r2 *
                                   (-0.5 +
                                    r2 * (1.0 / 24.0 +
                                          r2 * (-1.0 / 720.0 +
                                                r2 * (1.0 / 40320.0 +
                                                      r2 * (-1.0 / 3628800.0 +
                                                            r2 * (1.0 / 479001600.0))))));
        switch (qi) {
            case 0: *sin_out = s; *cos_out = c; return;
            case 1: *sin_out = c; *cos_out = -s; return;
            case 2: *sin_out = -s; *cos_out = -c; return;
            default: *sin_out = -c; *cos_out = s; return;
        }
    }
    // Very large arguments: reduce modulo 2*pi first. The result is exact for
    // the float inputs a game script can pass in practice (|x| < 1e7 takes the
    // branch above); this branch keeps the function total and deterministic.
    r = fmod_d(x, kTwoPi);
    qd = r * kTwoOverPi;
    const int64_t q = int64_t(qd >= 0.0 ? qd + 0.5 : qd - 0.5);
    r = (r - double(q) * kHalfPiHi) - double(q) * kHalfPiLo;
    const int qi = int(q & 3);
    const double r2 = r * r;
    const double s = r + r * r2 *
                             (-1.0 / 6.0 +
                              r2 * (1.0 / 120.0 +
                                    r2 * (-1.0 / 5040.0 +
                                          r2 * (1.0 / 362880.0 +
                                                r2 * (-1.0 / 39916800.0 +
                                                      r2 * (1.0 / 6227020800.0))))));
    const double c = 1.0 + r2 *
                               (-0.5 +
                                r2 * (1.0 / 24.0 +
                                      r2 * (-1.0 / 720.0 +
                                            r2 * (1.0 / 40320.0 +
                                                  r2 * (-1.0 / 3628800.0 +
                                                        r2 * (1.0 / 479001600.0))))));
    switch (qi) {
        case 0: *sin_out = s; *cos_out = c; return;
        case 1: *sin_out = c; *cos_out = -s; return;
        case 2: *sin_out = -s; *cos_out = -c; return;
        default: *sin_out = -c; *cos_out = s; return;
    }
}

// atan on the full real line. |x| > 1 is inverted, then the argument is
// shifted once by pi/6 so the Taylor kernel only sees |x| <= tan(pi/12).
double atan_d(double x) {
    if (is_nan(x)) return x;
    if (x == kInf) return kHalfPi;
    if (x == -kInf) return -kHalfPi;
    const bool negative = x < 0.0;
    if (negative) x = -x;
    bool inverted = false;
    if (x > 1.0) {
        x = 1.0 / x;
        inverted = true;
    }
    double add = 0.0;
    if (x > kTanPiOver12) {
        x = (x * kSqrt3 - 1.0) / (x + kSqrt3);
        add = kPi / 6.0;
    }
    const double x2 = x * x;
    const double kernel =
        -1.0 / 3.0 +
        x2 * (1.0 / 5.0 +
              x2 * (-1.0 / 7.0 +
                    x2 * (1.0 / 9.0 +
                          x2 * (-1.0 / 11.0 +
                                x2 * (1.0 / 13.0 +
                                      x2 * (-1.0 / 15.0 +
                                            x2 * (1.0 / 17.0 +
                                                  x2 * (-1.0 / 19.0 +
                                                        x2 * (1.0 / 21.0 +
                                                              x2 * (-1.0 / 23.0 +
                                                                    x2 * (1.0 / 25.0 +
                                                                          x2 * (-1.0 / 27.0))))))))))));
    double r = add + x + x * x2 * kernel;
    if (inverted) r = kHalfPi - r;
    return negative ? -r : r;
}

double atan2_d(double y, double x) {
    if (is_nan(x) || is_nan(y)) return kNaN;
    if (x > 0.0) return atan_d(y / x);
    if (x < 0.0) return atan_d(y / x) + (y >= 0.0 ? kPi : -kPi);
    if (y > 0.0) return kHalfPi;
    if (y < 0.0) return -kHalfPi;
    return 0.0;  // atan2(+-0, +-0): fixed at +0, no signed-zero dependence
}

double exp_d(double x) {
    if (is_nan(x)) return x;
    if (x > 709.782712893383973096) return kInf;
    if (x < -745.13321910194110842) return 0.0;
    const double kd = floor_d(x * 1.44269504088896340735992468100189214 + 0.5);
    const int k = int(kd);
    const double r = x - kd * kLn2;
    const double p =
        1.0 + r * (1.0 + r * (0.5 + r * (1.0 / 6.0 +
                                         r * (1.0 / 24.0 +
                                              r * (1.0 / 120.0 +
                                                   r * (1.0 / 720.0 +
                                                        r * (1.0 / 5040.0 +
                                                             r * (1.0 / 40320.0 +
                                                                  r * (1.0 / 362880.0 +
                                                                       r * (1.0 / 3628800.0 +
                                                                            r * (1.0 / 39916800.0 +
                                                                                 r * (1.0 / 479001600.0 +
                                                                                      r / 6227020800.0))))))))))));
    return p * pow2i(k);
}

double log_d(double x) {
    if (is_nan(x)) return x;
    if (x < 0.0) return kNaN;
    if (x == 0.0) return -kInf;
    if (x == kInf) return x;
    uint64_t u = bits_of(x);
    int e = int((u >> 52) & 0x7ff);
    if (e == 0) {
        // Subnormal: scale into the normal range and correct the exponent.
        x *= 4503599627370496.0;  // 2^52
        u = bits_of(x);
        e = int((u >> 52) & 0x7ff) - 52;
    }
    e -= 1023;
    u = (u & 0x000fffffffffffffull) | (uint64_t(1023) << 52);
    double m = from_bits(u);  // [1, 2)
    if (m > kSqrt2) {
        m *= 0.5;
        ++e;
    }
    const double f = (m - 1.0) / (m + 1.0);
    const double f2 = f * f;
    const double s = f * (2.0 + f2 * (2.0 / 3.0 +
                                      f2 * (2.0 / 5.0 +
                                            f2 * (2.0 / 7.0 +
                                                  f2 * (2.0 / 9.0 +
                                                        f2 * (2.0 / 11.0 +
                                                              f2 * (2.0 / 13.0)))))));
    return double(e) * kLn2 + s;
}

double fmod_d(double x, double y) {
    if (is_nan(x) || is_nan(y)) return kNaN;
    if (x == kInf || x == -kInf || y == 0.0) return kNaN;
    if (y == kInf || y == -kInf) return x;
    double ax = x < 0.0 ? -x : x;
    const double ay = y < 0.0 ? -y : y;
    if (ax < ay) return x;
    // Binary long division: scale the divisor to the largest power of two not
    // greater than ax, then subtract it back down. Both operations are exact
    // for the power-of-two scalings, so the remainder is deterministic.
    double d = ay;
    while (d <= ax * 0.5) d *= 2.0;
    while (ax >= ay) {
        if (ax >= d) ax -= d;
        d *= 0.5;
    }
    return x < 0.0 ? -ax : ax;
}

double sqrt_d(double x) {
    if (is_nan(x)) return x;
    if (x < 0.0) return kNaN;
    if (x == 0.0 || x == kInf) return x;
    uint64_t u = bits_of(x);
    int e = int((u >> 52) & 0x7ff);
    if (e == 0) {
        // Subnormal: normalize first, then apply the exponent correction.
        x *= 18014398509481984.0;  // 2^54
        u = bits_of(x);
        e = int((u >> 52) & 0x7ff) - 54;
    }
    e -= 1023;
    u = (u & 0x000fffffffffffffull) | (uint64_t(1023) << 52);
    const double m = from_bits(u);  // [1, 2)
    int half = e / 2;
    if (half * 2 > e) --half;
    const int odd = e - 2 * half;
    double y = m * pow2i(half) * (odd ? kSqrt2 : 1.0);
    // Newton from a seed within a factor 1.07 of the root: five iterations
    // reach double precision. Every step is a plain IEEE division/add.
    for (int i = 0; i < 5; ++i) y = 0.5 * (y + x / y);
    return y;
}

double pow_d(double x, double y) {
    if (y == 0.0) return 1.0;
    if (x == 1.0) return 1.0;
    if (is_nan(x) || is_nan(y)) return kNaN;
    if (x == 0.0) return y > 0.0 ? 0.0 : kInf;
    if (x < 0.0) {
        const double yi = floor_d(y);
        if (yi != y || !(y > -9007199254740992.0 && y < 9007199254740992.0)) return kNaN;
        const double r = exp_d(y * log_d(-x));
        return (int64_t(yi) & 1) ? -r : r;
    }
    if (x == kInf) return y > 0.0 ? kInf : 0.0;
    return exp_d(y * log_d(x));
}

}  // namespace

#ifndef AMR_INLINE_SQRT
float sqrt(float x) {
    // IEEE-754 requires sqrt to be correctly rounded, and both targets use
    // their hardware square root (Apple arm64 vsqrt, Vita VFP vsqrt.f32); the
    // bit dumps and the unit test confirm it. The software sqrt_d below is for
    // asin/acos, where it is off the per-tick path.
    return std::sqrt(x);
}
double sqrt(double x) {
    // IEEE-754 square root, preserving binary64 geometry distances.
    return std::sqrt(x);
}
#endif
float sin(float x) {
    double s, c;
    sin_cos_d(double(x), &s, &c);
    return float(s);
}
double sin_double(double x) {
    double s, c;
    sin_cos_d(x, &s, &c);
    return s;
}
float cos(float x) {
    double s, c;
    sin_cos_d(double(x), &s, &c);
    return float(c);
}
float tan(float x) {
    double s, c;
    sin_cos_d(double(x), &s, &c);
    return float(s / c);
}
float atan(float x) { return float(atan_d(double(x))); }
float atan2(float y, float x) { return float(atan2_d(double(y), double(x))); }
double atan2(double y, double x) { return atan2_d(y, x); }
float asin(float x) {
    const double xd = double(x);
    if (is_nan(xd) || xd > 1.0 || xd < -1.0) return float(kNaNF);
    if (xd == 1.0) return float(kHalfPi);
    if (xd == -1.0) return float(-kHalfPi);
    return float(atan2_d(xd, sqrt_d(1.0 - xd * xd)));
}
float acos(float x) {
    const double xd = double(x);
    if (is_nan(xd) || xd > 1.0 || xd < -1.0) return float(kNaNF);
    if (xd == 1.0) return 0.f;
    if (xd == -1.0) return float(kPi);
    return float(atan2_d(sqrt_d(1.0 - xd * xd), xd));
}
float exp(float x) { return float(exp_d(double(x))); }
float log(float x) { return float(log_d(double(x))); }
double pow_double(double x, double y) { return pow_d(x, y); }
float pow(float x, float y) { return float(pow_d(double(x), double(y))); }
float fmod(float x, float y) { return float(fmod_d(double(x), double(y))); }

uint64_t fp_control() {
#if defined(__aarch64__)
    uint64_t v = 0;
    __asm__ volatile("mrs %0, fpcr" : "=r"(v));
    return v;
#elif defined(__arm__)
    uint32_t v = 0;
    __asm__ volatile("vmrs %0, fpscr" : "=r"(v));
    return v;
#else
    return 0;
#endif
}

uint64_t configure_fp() {
#if defined(__aarch64__)
    uint64_t v = fp_control();
    // FPCR: FZ bit 24, FZ16 bit 19, DN bit 25, RMode bits 22-23.
    v &= ~((uint64_t(1) << 24) | (uint64_t(1) << 25) | (uint64_t(1) << 19) |
           (uint64_t(3) << 22));
    __asm__ volatile("msr fpcr, %0" : : "r"(v));
    __asm__ volatile("isb");
    return fp_control();
#elif defined(__arm__)
    uint32_t v = uint32_t(fp_control());
    // FPSCR: FZ bit 24, DN bit 25, RMode bits 22-23.
    v &= ~((uint32_t(1) << 24) | (uint32_t(1) << 25) | (uint32_t(3) << 22));
    __asm__ volatile("vmsr fpscr, %0" : : "r"(v));
    return fp_control();
#else
    return 0;
#endif
}

}  // namespace detmath
}  // namespace amr

#endif  // AMR_DETMATH_STDLIB

namespace amr {
namespace detmath {
float inverse_sqrt_estimate(float x) {
    uint32_t bits;
    std::memcpy(&bits, &x, 4);
    const uint32_t size = bits & 0x7fffffffu;
    if (size > 0x7f800000u) bits |= 0x00400000u;                      // no number stays no number
    else if (size < 0x00800000u) bits = (bits ^ size) | 0x7f800000u;  // a denormal counts as zero
    else if (bits >> 31) bits = 0xffc00000u;
    else if (size == 0x7f800000u) bits = 0;
    else {
        // Two exponents share the table. The other ones move the exponent of the answer by half as much.
        const uint32_t moved = bits + 0x00800000u;
        bits = 0x3f000000u + (uint32_t(kInverseRoots[(moved >> 11) & 8191u]) << 11) + (64u << 23) - (moved >> 24 << 23);
    }
    std::memcpy(&x, &bits, 4);
    return x;
}

}  // namespace detmath
}  // namespace amr
