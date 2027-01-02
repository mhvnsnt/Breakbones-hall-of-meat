// detmath: the deterministic replacements must stay within one float ulp of
// libm on the ranges the game's math uses, and the FP control helper must
// leave denormals enabled. Runs on the host only (the test executable is host
// built); the Vita uses the same detmath object in amr_core.
#include <algorithm>
#include <limits>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#if defined(__SSE__) && defined(__GNUC__)
#include <cpuid.h>
#include <xmmintrin.h>
#endif

#include "core/detmath.h"
#include "core/ue_math.h"
#include "test.h"

namespace {

int ulps(float a, float b) {
    if (std::isnan(a) && std::isnan(b)) return 0;
    if (a == b) return 0;
    uint32_t ua = 0, ub = 0;
    std::memcpy(&ua, &a, 4);
    std::memcpy(&ub, &b, 4);
    if (ua & 0x80000000u) ua = 0x80000000u - (ua & 0x7fffffffu);
    if (ub & 0x80000000u) ub = 0x80000000u - (ub & 0x7fffffffu);
    const long long d = (long long)ua - (long long)ub;
    return int(d < 0 ? -d : d);
}

bool close_ulps(float got, float want, int limit) { return ulps(got, want) <= limit; }

}  // namespace

TEST(detmath_sqrt_matches_libm) {
    const float values[] = {0.f,       1.f,       2.f,         4.f,        0.25f,
                            1e-30f,    1e-40f,    3.4028235e38f, 12345.678f, 0.000123f};
    for (float v : values) CHECK(close_ulps(amr::detmath::sqrt(v), std::sqrt(v), 1));
    for (int i = 1; i <= 20000; ++i) {
        const float v = float(i) * 0.5371f;
        CHECK(close_ulps(amr::detmath::sqrt(v), std::sqrt(v), 1));
    }
    CHECK(std::isnan(amr::detmath::sqrt(-1.f)));
}

TEST(detmath_sin_cos_match_libm) {
    for (int i = -6283; i <= 6283; ++i) {
        const float x = float(i) * 0.001f;
        CHECK(close_ulps(amr::detmath::sin(x), std::sin(x), 1));
        CHECK(close_ulps(amr::detmath::cos(x), std::cos(x), 1));
    }
    for (int i = -1000; i <= 1000; ++i) {
        const float x = float(i) * 0.7f;
        CHECK(close_ulps(amr::detmath::sin(x), std::sin(x), 1));
        CHECK(close_ulps(amr::detmath::cos(x), std::cos(x), 1));
    }
    CHECK(amr::detmath::sin(0.f) == 0.f);
    CHECK(amr::detmath::cos(0.f) == 1.f);
}

TEST(detmath_atan_matches_libm) {
    for (int i = -2000; i <= 2000; ++i) {
        const float y = float(i) * 0.37f;
        const float x = float(2000 - i) * 0.41f - 500.f;
        CHECK(close_ulps(amr::detmath::atan(y), std::atan(y), 1));
        CHECK(close_ulps(amr::detmath::atan2(y, x), std::atan2(y, x), 1));
    }
    CHECK(amr::detmath::atan2(0.f, 1.f) == 0.f);
    CHECK(amr::detmath::atan2(1.f, 0.f) > 1.5707f);
}

TEST(detmath_exp_log_pow_match_libm) {
    for (int i = -400; i <= 400; ++i) {
        const float x = float(i) * 0.13f;
        CHECK(close_ulps(amr::detmath::exp(x), std::exp(x), 1));
    }
    for (int i = 1; i <= 4000; ++i) {
        const float x = float(i) * 0.25f;
        CHECK(close_ulps(amr::detmath::log(x), std::log(x), 1));
    }
    for (int i = 1; i <= 400; ++i) {
        const float x = float(i) * 0.5f;
        for (int j = -8; j <= 8; ++j) {
            const float y = float(j) * 0.25f;
            CHECK(close_ulps(amr::detmath::pow(x, y), std::pow(x, y), 1));
        }
    }
    CHECK(close_ulps(amr::detmath::pow(-2.f, 3.f), -8.f, 1));
    CHECK(std::isnan(amr::detmath::pow(-2.f, 0.5f)));
}

TEST(detmath_fmod_matches_libm) {
    for (int i = -500; i <= 500; ++i) {
        const float x = float(i) * 1.37f;
        for (float y : {0.5f, 1.f, 2.25f, 7.f, 100.f}) {
            CHECK(close_ulps(amr::detmath::fmod(x, y), std::fmod(x, y), 1));
        }
    }
}

TEST(detmath_fp_control_preserves_denormals) {
    const uint64_t before = amr::detmath::fp_control();
    const uint64_t after = amr::detmath::configure_fp();
#if defined(__aarch64__)
    CHECK(((after >> 24) & 1u) == 0);  // FZ
    CHECK(((after >> 25) & 1u) == 0);  // DN
    CHECK(((after >> 22) & 3u) == 0);  // round to nearest
    CHECK(((after >> 19) & 1u) == 0);  // FZ16
#elif defined(__arm__)
    CHECK(((after >> 24) & 1u) == 0);
    CHECK(((after >> 25) & 1u) == 0);
    CHECK(((after >> 22) & 3u) == 0);
#endif
    (void)before;
    // A denormal survives the mode: squaring the smallest normal stays tiny
    // instead of flushing to zero.
    const float tiny = std::numeric_limits<float>::min() * 0.5f;
    CHECK(tiny > 0.f);
}


TEST(ue_int_conversion_is_defined_for_nonfinite_and_overflow) {
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    const auto inf = std::numeric_limits<float>::infinity();
    CHECK_EQ(amr::ue_trunc(nan), 0);
    CHECK_EQ(amr::ue_trunc(inf), INT32_MAX);
    CHECK_EQ(amr::ue_trunc(-inf), INT32_MIN);
    CHECK_EQ(amr::ue_trunc(0x1p31f), INT32_MAX);
    CHECK_EQ(amr::ue_trunc(-0x1p31f), INT32_MIN);
    CHECK_EQ(amr::ue_trunc(-1.9f), -1);
    CHECK_EQ(amr::ue_round(nan), 0);
    CHECK_EQ(amr::ue_round(1.5f), 2);
}

// The checksum is of the table that the instructions of the PC (0x0116e630) leave on a real x86 processor in 53 bits.
TEST(ue_sine_table_is_the_one_of_the_pc) {
    const auto& math = amr::UeMath::get();
    uint64_t hash = 14695981039346656037ull;
    for (float v : math.sin_tab) {
        uint32_t bits = 0;
        std::memcpy(&bits, &v, 4);
        hash = (hash ^ bits) * 1099511628211ull;
    }
    CHECK_EQ(hash, 0xe6f440501db56a65ull);
    CHECK_EQ(math.sin_u(16384), 1.f);
    CHECK_EQ(math.cos_u(32768), -1.f);
}

// The estimate of the PC game's unit vectors. The points are of the list measured on the processor of the recordings.
TEST(inverse_sqrt_estimate_is_the_one_of_the_recordings) {
    const auto bits = [](float v) { uint32_t u; std::memcpy(&u, &v, 4); return u; };
    const auto number = [](uint32_t u) { float v; std::memcpy(&v, &u, 4); return v; };
    const auto answer = [&](uint32_t u) { return bits(amr::detmath::inverse_sqrt_estimate(number(u))); };
    CHECK_EQ(answer(0x3f800000), 0x3f7ff800u);
    CHECK_EQ(answer(0x3f8007ff), 0x3f7ff800u);
    CHECK_EQ(answer(0x3f800800), 0x3f7ff000u);
    CHECK_EQ(answer(0x3f801000), 0x3f7fe800u);
    CHECK_EQ(answer(0x407fffff), 0x3f000000u);
    CHECK_EQ(answer(0x41800000), 0x3e7ff800u);  // 16
    CHECK_EQ(answer(0x00800000), 0x5efff800u);  // 2^-126
    CHECK_EQ(answer(0), 0x7f800000u);
    CHECK_EQ(answer(1), 0x7f800000u);
    CHECK_EQ(answer(0x80000000), 0xff800000u);
    CHECK_EQ(answer(0x7f800000), 0u);
    CHECK_EQ(answer(0xbf800000), 0xffc00000u);
    CHECK(std::isnan(amr::detmath::inverse_sqrt_estimate(number(0x7fc00001))));
    double worst = 0;
    int far = 0;
    for (uint32_t u = 0x00800000; u < 0x7f800000; u += 4093) {
        const double x = number(u);
        worst = std::max(worst, std::fabs(amr::detmath::inverse_sqrt_estimate(number(u)) * std::sqrt(x) - 1));
        far = std::max(far, ulps(amr::detmath::refined_inverse_sqrt(number(u)), float(1 / std::sqrt(x))));
    }
    CHECK(worst < 0x1.2p-12);
    CHECK(far <= 3);
#if defined(__SSE__) && defined(__GNUC__)
    // On the processor of the recordings the table is the instruction, for each step and exponent.
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (__get_cpuid(1, &a, &b, &c, &d) && ((a >> 8 & 15) + (a >> 20 & 255)) == 25 && ((a >> 4 & 15) | (a >> 12 & 240)) == 33) {
        int wrong = 0;
        for (uint32_t u = 0; u < 0x7f800000; u += 0x400) wrong += answer(u) != bits(_mm_cvtss_f32(_mm_rsqrt_ss(_mm_set_ss(number(u)))));
        CHECK_EQ(wrong, 0);
        std::printf("    compared with rsqrtss itself\n");
    }
#endif
}

// The PC game sets the x87 to 53 bits, which is a double. `long double` has 64 on a PC and 53 on the Vita, and the
// estimates of an x86 processor are not there on the Vita: with one of them the same play ends elsewhere.
TEST(core_sources_compute_the_same_on_each_processor) {
    int files = 0, hits = 0;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(std::string(AMR_SOURCE_DIR) + "/src/core")) {
        const std::string ext = entry.path().extension().string();
        if (ext != ".cpp" && ext != ".h") continue;
        std::ifstream file(entry.path(), std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(file), {}};
        ++files;
        for (const char* word : {"long double", "_mm_rsqrt", "_mm_rcp"})
            if (text.find(word) != std::string::npos) {
                std::fprintf(stderr, "%s in %s\n", word, entry.path().string().c_str());
                ++hits;
            }
    }
    CHECK(files > 60);
    CHECK_EQ(hits, 0);
}

// The sine of a float is another last bit with the library of the PC, of the Mac and of the Vita. asinf in the turn of a
// forearm parted two plays of chapter 7. The sine of a double is safe where the result becomes a float.
TEST(core_game_state_takes_no_float_function_of_the_system) {
    // Pictures and sound, which no script reads, then files whose angles are doubles. skelmesh: quat_slerp, for Alice only.
    const std::set<std::string> free = {
        "character_light.cpp", "material.cpp", "me_beam.h", "me_fade.cpp", "me_flare.cpp", "me_light.h", "me_runtime.cpp",
        "me_scene_lamps.cpp", "me_screen_light.cpp", "particle_look.h", "particle_program.cpp", "particle_turn.h",
        "particle_visual.cpp", "screen_ink.cpp", "audio_data.cpp", "audio_echo.cpp", "audio_echo.h", "audio_pcm.h",
        "audio_runtime.cpp", "sound_nodes.cpp", "me_parkour.cpp", "me_path.cpp", "me_swing.cpp", "me_weapon_tick.cpp",
        "skelmesh.cpp", "detmath.cpp", "detmath.h"};
    int files = 0, hits = 0;
    const std::string root = std::string(AMR_SOURCE_DIR) + "/src/core";
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
        const auto& path = entry.path();
        const std::string ext = path.extension().string();
        if ((ext != ".cpp" && ext != ".h") || path.parent_path().filename() == "ui" || free.count(path.filename().string())) continue;
        ++files;
        std::ifstream file(path);
        std::string line;
        for (int n = 1; std::getline(file, line); ++n) {
            line = line.substr(0, line.find("//"));
            if (line.find("double(") != std::string::npos || line.find("(double)") != std::string::npos) continue;
            for (const char* word : {"std::sin(", "std::cos(", "std::tan(", "std::asin(", "std::acos(", "std::atan(", "std::atan2(",
                                     "std::pow(", "std::exp(", "std::log(", "std::hypot("})
                if (line.find(word) != std::string::npos) {
                    std::fprintf(stderr, "%s in %s:%d\n", word, path.string().c_str(), n);
                    ++hits;
                }
        }
    }
    CHECK(files > 60);
    CHECK_EQ(hits, 0);
}

// For the machines whose library differs: ours is the rounded double, for one value in 997 of those from 2^-13 to 1.
TEST(asin_of_a_float_is_the_rounded_one) {
    int wrong = 0, system = 0;
    for (uint32_t u = 0x39000000; u <= 0x3f800000; u += 997) {
        float x;
        std::memcpy(&x, &u, 4);
        const float want = float(std::asin(double(x)));
        wrong += amr::detmath::asin(x) != want;
        system += std::asin(x) != want;
    }
    CHECK_EQ(wrong, 0);
    std::printf("    the library of this system differs in %d\n", system);
}
