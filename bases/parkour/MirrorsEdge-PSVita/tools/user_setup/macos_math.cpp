// Match the Windows setup's rounding at the RGB9E5 quantization boundary.
// The arm64 single-precision power function differs by one ulp on some sRGB
// samples. Evaluate in double precision and round once at the float boundary.
// Only the two offline scene executables link this symbol as powf.
#include <cmath>

extern "C" float me_setup_powf(float base, float exponent) {
    return static_cast<float>(std::pow(double(base), double(exponent)));
}
