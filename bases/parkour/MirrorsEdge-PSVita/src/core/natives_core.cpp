// Core natives: the operators and intrinsics of Core.Object. Registered by
// function path so the native indices come from the game's own packages.
// Semantics follow UE3 behaviour; divergences are listed in
// docs/KNOWN_DIVERGENCES.md.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

#include "detmath.h"
#include "pc_placement.h"
#include "ue_math.h"
#include "config.h"
#include "vm.h"
#include "world.h"
#include "core_operators.h"

namespace amr {

namespace {

// Deterministic generator (the original uses the CRT rand; values differ).
uint32_t g_rng = 0x12345678u;
// The verified CRT stream is shared by qualified retail rand() callers. Keep
// it separate from the legacy full-width portable stream used elsewhere.
uint32_t g_crt_rng = 0x12345678u;
// The accepted W1 projectile sequence starts independently of Kismet.
thread_local uint32_t g_projectile_rng = 1;
// The PC draws the noise of her camera from the shared stream every tick. Its own stream leaves the draws of the game alone.
thread_local uint32_t g_noise_rng = 1;
float frand() {
    return float(core_natives_random_draw() >> 8) / 16777216.f;  // [0, 1)
}
int32_t rand_helper(int32_t a) {
    return a > 0 ? std::min(ue_trunc(frand() * float(a)), a - 1) : 0;
}

#define NATIVE(name) void name(Vm& vm, Frame& f, Object* self, uint8_t* r)
#define R_INT(v) do { if (r) put_int(r, (v)); } while (0)
#define R_FLOAT(v) do { if (r) put_float(r, (v)); } while (0)
#define R_BOOL(v) do { if (r) put_bool(r, (v)); } while (0)
#define R_BYTE(v) do { if (r) put_byte(r, (v)); } while (0)
#define R_STR(v) do { if (r) put_str(r, (v)); } while (0)
#define R_VEC(v) do { if (r) put_vec(r, (v)); } while (0)
#define R_ROT(v) do { if (r) put_rot(r, (v)); } while (0)

Vec3 get_vec(Vm& vm, Frame& f) { Vec3 v{}; vm.get_struct(f, &v, sizeof v); return v; }
Rot3 get_rot(Vm& vm, Frame& f) { Rot3 v{}; vm.get_struct(f, &v, sizeof v); return v; }

Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
Vec3 safe_normal(Vec3 a) {
    float sq = dot(a, a);
    if (sq == 1.f) return a;
    if (sq < 1e-8f) return {0, 0, 0};
    return a * (1.f / detmath::sqrt(sq));
}
Rot3 rot_scale(Rot3 a, float s) { return {ue_trunc(a.pitch * s), ue_trunc(a.yaw * s), ue_trunc(a.roll * s)}; }
Vec3 transform_normal(Rot3 r, Vec3 v, bool inverse) {
    float x[3], y[3], z[3];
    rot_axes(r.pitch, r.yaw, r.roll, x, y, z);
    if (inverse) return {v.x * x[0] + v.y * x[1] + v.z * x[2], v.x * y[0] + v.y * y[1] + v.z * y[2],
                         v.x * z[0] + v.y * z[1] + v.z * z[2]};
    return {v.x * x[0] + v.y * y[0] + v.z * z[0], v.x * x[1] + v.y * y[1] + v.z * z[1],
            v.x * x[2] + v.y * y[2] + v.z * z[2]};
}

// FString helpers with UE3's clamping rules.
std::string fmid(const std::string& s, int32_t start, int32_t count) {
    int64_t end = int64_t(start) + count;
    int32_t len = int32_t(s.size());
    int32_t a = std::clamp(start, 0, len);
    int32_t b = int32_t(std::clamp<int64_t>(end, a, len));
    return s.substr(size_t(a), size_t(b - a));
}
std::string fleft(const std::string& s, int32_t n) { return fmid(s, 0, std::clamp(n, 0, int32_t(s.size()))); }
std::string fright(const std::string& s, int32_t n) {
    int32_t len = int32_t(s.size());
    return fmid(s, len - std::clamp(n, 0, len), INT32_MAX);
}
std::string upper(std::string s) { for (char& c : s) c = char(std::toupper(uint8_t(c))); return s; }
std::string lower(std::string s) { for (char& c : s) c = char(std::tolower(uint8_t(c))); return s; }
int32_t finstr(const std::string& s, const std::string& sub, bool from_right = false, bool ignore_case = false,
               int32_t start = -1) {
    std::string a = ignore_case ? upper(s) : s, b = ignore_case ? upper(sub) : sub;
    if (from_right) {
        size_t from = start < 0 || start > int32_t(a.size()) ? std::string::npos : size_t(start);
        size_t p = a.rfind(b, from);
        return p == std::string::npos ? -1 : int32_t(p);
    }
    size_t from = start < 0 ? 0 : size_t(start);
    if (from > a.size()) return -1;
    size_t p = a.find(b, from);
    return p == std::string::npos ? -1 : int32_t(p);
}

// ---- bool --------------------------------------------------------------
NATIVE(Not_PreBool) { core_op::Not_PreBool(vm, f, r); }
NATIVE(EqualEqual_BoolBool) { bool a = vm.get_bool(f), b = vm.get_bool(f); vm.finish(f); R_BOOL(a == b); }
NATIVE(NotEqual_BoolBool) { bool a = vm.get_bool(f), b = vm.get_bool(f); vm.finish(f); R_BOOL(a != b); }
NATIVE(XorXor_BoolBool) { bool a = vm.get_bool(f), b = vm.get_bool(f); vm.finish(f); R_BOOL(a != b); }
NATIVE(AndAnd_BoolBool) { core_op::AndAnd_BoolBool(vm, f, r); }
NATIVE(OrOr_BoolBool) { core_op::OrOr_BoolBool(vm, f, r); }

// ---- byte ----------------------------------------------------------------
#define BYTE_REF_OP(name, expr)                                          \
    NATIVE(name) {                                                       \
        uint8_t t = 0;                                                   \
        uint8_t* a = vm.get_ref(f, &t);                                  \
        expr;                                                            \
    }
BYTE_REF_OP(MultiplyEqual_ByteByte, { uint8_t b = vm.get_byte(f); vm.finish(f); *a = uint8_t(*a * b); R_BYTE(*a); })
BYTE_REF_OP(DivideEqual_ByteByte, { uint8_t b = vm.get_byte(f); vm.finish(f); if (b) *a = uint8_t(*a / b); R_BYTE(b ? *a : 0); })
BYTE_REF_OP(AddEqual_ByteByte, { uint8_t b = vm.get_byte(f); vm.finish(f); *a = uint8_t(*a + b); R_BYTE(*a); })
BYTE_REF_OP(SubtractEqual_ByteByte, { uint8_t b = vm.get_byte(f); vm.finish(f); *a = uint8_t(*a - b); R_BYTE(*a); })
BYTE_REF_OP(MultiplyEqual_ByteFloat, { float b = vm.get_float(f); vm.finish(f); *a = uint8_t(ue_trunc(*a * b)); R_BYTE(*a); })
BYTE_REF_OP(AddAdd_PreByte, { vm.finish(f); ++*a; R_BYTE(*a); })
BYTE_REF_OP(SubtractSubtract_PreByte, { vm.finish(f); --*a; R_BYTE(*a); })
BYTE_REF_OP(AddAdd_Byte, { vm.finish(f); uint8_t o = *a; ++*a; R_BYTE(o); })
BYTE_REF_OP(SubtractSubtract_Byte, { vm.finish(f); uint8_t o = *a; --*a; R_BYTE(o); })

// ---- int -----------------------------------------------------------------
#define INT_BIN(name, expr) NATIVE(name) { int32_t a = vm.get_int(f), b = vm.get_int(f); vm.finish(f); R_INT(expr); }
#define INT_CMP(name, expr) NATIVE(name) { int32_t a = vm.get_int(f), b = vm.get_int(f); vm.finish(f); R_BOOL(expr); }
INT_BIN(Multiply_IntInt, int32_t(uint32_t(a) * uint32_t(b)))
INT_BIN(Add_IntInt, int32_t(uint32_t(a) + uint32_t(b)))
INT_BIN(Subtract_IntInt, int32_t(uint32_t(a) - uint32_t(b)))
INT_BIN(LessLess_IntInt, int32_t(uint32_t(a) << (b & 31)))
INT_BIN(GreaterGreater_IntInt, a >> (b & 31))
INT_BIN(GreaterGreaterGreater_IntInt, int32_t(uint32_t(a) >> (b & 31)))
INT_BIN(And_IntInt, a & b)
INT_BIN(Xor_IntInt, a ^ b)
INT_BIN(Or_IntInt, a | b)
INT_BIN(Min, std::min(a, b))
INT_BIN(Max, std::max(a, b))
INT_CMP(Less_IntInt, a < b)
INT_CMP(Greater_IntInt, a > b)
INT_CMP(LessEqual_IntInt, a <= b)
INT_CMP(GreaterEqual_IntInt, a >= b)
INT_CMP(EqualEqual_IntInt, a == b)
INT_CMP(NotEqual_IntInt, a != b)
// PC 011472B0 wraps each input before comparing. For an exact half
// turn it is the larger wrapped value that is clockwise.
NATIVE(ClockwiseFrom_IntInt) {
    const int32_t a = vm.get_int(f) & 0xffff;
    const int32_t b = vm.get_int(f) & 0xffff;
    vm.finish(f);
    R_BOOL(std::abs(a - b) > 32768 ? a < b : a > b);
}

NATIVE(Divide_IntInt) {
    int32_t a = vm.get_int(f), b = vm.get_int(f);
    vm.finish(f);
    if (!b) vm.warn(f, "Divide by zero");
    R_INT(b ? a / b : 0);
}
NATIVE(Percent_IntInt) {
    int32_t a = vm.get_int(f), b = vm.get_int(f);
    vm.finish(f);
    if (!b) vm.warn(f, "Modulo by zero");
    R_INT(b ? a % b : 0);
}
NATIVE(Complement_PreInt) { int32_t a = vm.get_int(f); vm.finish(f); R_INT(~a); }
NATIVE(Subtract_PreInt) { int32_t a = vm.get_int(f); vm.finish(f); R_INT(int32_t(0u - uint32_t(a))); }
NATIVE(Rand) { int32_t a = vm.get_int(f); vm.finish(f); R_INT(rand_helper(a)); }
NATIVE(Clamp) {
    int32_t v = vm.get_int(f), a = vm.get_int(f), b = vm.get_int(f);
    vm.finish(f);
    R_INT(v < a ? a : (v < b ? v : b));
}
#define INT_REF_OP(name, expr)                                           \
    NATIVE(name) {                                                       \
        int32_t t = 0;                                                   \
        int32_t* a = reinterpret_cast<int32_t*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&t))); \
        expr;                                                            \
    }
INT_REF_OP(MultiplyEqual_IntFloat, { float b = vm.get_float(f); vm.finish(f); *a = ue_trunc(*a * b); R_INT(*a); })
INT_REF_OP(DivideEqual_IntFloat, { float b = vm.get_float(f); vm.finish(f); *a = ue_trunc(b != 0.f ? *a / b : 0.f); R_INT(*a); })
INT_REF_OP(AddEqual_IntInt, { int32_t b = vm.get_int(f); vm.finish(f); *a = int32_t(uint32_t(*a) + uint32_t(b)); R_INT(*a); })
INT_REF_OP(SubtractEqual_IntInt, { int32_t b = vm.get_int(f); vm.finish(f); *a = int32_t(uint32_t(*a) - uint32_t(b)); R_INT(*a); })
INT_REF_OP(AddAdd_PreInt, { vm.finish(f); *a = int32_t(uint32_t(*a) + 1u); R_INT(*a); })
INT_REF_OP(SubtractSubtract_PreInt, { vm.finish(f); *a = int32_t(uint32_t(*a) - 1u); R_INT(*a); })
INT_REF_OP(AddAdd_Int, { vm.finish(f); int32_t o = *a; *a = int32_t(uint32_t(*a) + 1u); R_INT(o); })
INT_REF_OP(SubtractSubtract_Int, { vm.finish(f); int32_t o = *a; *a = int32_t(uint32_t(*a) - 1u); R_INT(o); })

// ---- float ---------------------------------------------------------------
#define FL_BIN(name, expr) NATIVE(name) { float a = vm.get_float(f), b = vm.get_float(f); vm.finish(f); R_FLOAT(expr); }
#define FL_CMP(name, expr) NATIVE(name) { float a = vm.get_float(f), b = vm.get_float(f); vm.finish(f); R_BOOL(expr); }
#define FL_UN(name, expr) NATIVE(name) { float a = vm.get_float(f); vm.finish(f); R_FLOAT(expr); }
FL_BIN(MultiplyMultiply_FloatFloat, detmath::pow(a, b))
FL_BIN(Multiply_FloatFloat, a * b)
FL_BIN(Add_FloatFloat, a + b)
FL_BIN(Subtract_FloatFloat, a - b)
FL_BIN(FMin, std::min(a, b))
FL_BIN(FMax, std::max(a, b))
NATIVE(Less_FloatFloat) { core_op::Less_FloatFloat(vm, f, r); }
NATIVE(Greater_FloatFloat) { core_op::Greater_FloatFloat(vm, f, r); }
NATIVE(LessEqual_FloatFloat) { core_op::LessEqual_FloatFloat(vm, f, r); }
NATIVE(GreaterEqual_FloatFloat) { core_op::GreaterEqual_FloatFloat(vm, f, r); }
FL_CMP(EqualEqual_FloatFloat, a == b)
FL_CMP(NotEqual_FloatFloat, a != b)
FL_CMP(ComplementEqual_FloatFloat, std::fabs(a - b) < 1.e-4f)
FL_UN(Subtract_PreFloat, -a)
FL_UN(Abs, std::fabs(a))
FL_UN(Sin, detmath::sin(a))
FL_UN(Cos, detmath::cos(a))
FL_UN(Tan, detmath::tan(a))
FL_UN(Atan, detmath::atan(a))
FL_UN(Exp, detmath::exp(a))
FL_UN(Loge, detmath::log(a))
FL_UN(Sqrt, detmath::sqrt(a))
FL_UN(Square, a * a)
NATIVE(Divide_FloatFloat) {
    float a = vm.get_float(f), b = vm.get_float(f);
    vm.finish(f);
    if (b == 0.f) vm.warn(f, "Divide by zero");
    R_FLOAT(a / b);
}
NATIVE(Percent_FloatFloat) {
    float a = vm.get_float(f), b = vm.get_float(f);
    vm.finish(f);
    if (b == 0.f) vm.warn(f, "Modulo by zero");
    R_FLOAT(b != 0.f ? detmath::fmod(a, b) : 0.f);
}
NATIVE(FRand) {
    vm.finish(f);
    // REQ-0030 RR_02: cooked SpecialMoveStarted calls the cooked RandRange.
    // Qualify this FRand caller without changing other gameplay RNG streams.
    const auto* caller = f.prev ? f.prev->node : nullptr;
    if (caller && caller->export_index == 12441 &&
        caller->path() == "AliceGame.ASM_Hysteria.SpecialMoveStarted" &&
        f.node && f.node->path() == "Core.Object.RandRange") {
        R_FLOAT(float(core_natives_crt_rand()) * (1.f / 32767.f));
    } else {
        R_FLOAT(frand());
    }
}
NATIVE(Round) { float a = vm.get_float(f); vm.finish(f); R_INT(ue_round(a)); }
NATIVE(FClamp) {
    float v = vm.get_float(f), a = vm.get_float(f), b = vm.get_float(f);
    vm.finish(f);
    R_FLOAT(v < a ? a : (v < b ? v : b));
}
NATIVE(Lerp) {
    float a = vm.get_float(f), b = vm.get_float(f), t = vm.get_float(f);
    vm.finish(f);
    R_FLOAT(a + t * (b - a));
}
#define FL_REF_OP(name, expr)                                            \
    NATIVE(name) {                                                       \
        float t = 0;                                                     \
        float* a = reinterpret_cast<float*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&t))); \
        float b = vm.get_float(f);                                       \
        vm.finish(f);                                                    \
        expr;                                                            \
        R_FLOAT(*a);                                                     \
    }
FL_REF_OP(MultiplyEqual_FloatFloat, *a *= b)
FL_REF_OP(DivideEqual_FloatFloat, { if (b == 0.f) vm.warn(f, "Divide by zero"); *a /= b; })
FL_REF_OP(AddEqual_FloatFloat, *a += b)
FL_REF_OP(SubtractEqual_FloatFloat, *a -= b)

// ---- vector ----------------------------------------------------------------
NATIVE(Subtract_PreVector) { Vec3 a = get_vec(vm, f); vm.finish(f); R_VEC((Vec3{-a.x, -a.y, -a.z})); }
NATIVE(Multiply_VectorFloat) { Vec3 a = get_vec(vm, f); float b = vm.get_float(f); vm.finish(f); R_VEC(a * b); }
NATIVE(Multiply_FloatVector) { float a = vm.get_float(f); Vec3 b = get_vec(vm, f); vm.finish(f); R_VEC(b * a); }
NATIVE(Divide_VectorFloat) {
    Vec3 a = get_vec(vm, f);
    float b = vm.get_float(f);
    vm.finish(f);
    if (b == 0.f) vm.warn(f, "Divide by zero");
    float k = 1.f / b;
    R_VEC(a * k);
}
NATIVE(Add_VectorVector) { Vec3 a = get_vec(vm, f), b = get_vec(vm, f); vm.finish(f); R_VEC(a + b); }
NATIVE(Subtract_VectorVector) { Vec3 a = get_vec(vm, f), b = get_vec(vm, f); vm.finish(f); R_VEC(a - b); }
NATIVE(Multiply_VectorVector) {
    Vec3 a = get_vec(vm, f), b = get_vec(vm, f);
    vm.finish(f);
    R_VEC((Vec3{a.x * b.x, a.y * b.y, a.z * b.z}));
}
NATIVE(EqualEqual_VectorVector) {
    Vec3 a = get_vec(vm, f), b = get_vec(vm, f);
    vm.finish(f);
    R_BOOL(a.x == b.x && a.y == b.y && a.z == b.z);
}
NATIVE(NotEqual_VectorVector) {
    Vec3 a = get_vec(vm, f), b = get_vec(vm, f);
    vm.finish(f);
    R_BOOL(a.x != b.x || a.y != b.y || a.z != b.z);
}
NATIVE(Dot_VectorVector) { Vec3 a = get_vec(vm, f), b = get_vec(vm, f); vm.finish(f); R_FLOAT(dot(a, b)); }
NATIVE(Cross_VectorVector) { Vec3 a = get_vec(vm, f), b = get_vec(vm, f); vm.finish(f); R_VEC(cross(a, b)); }
#define VEC_REF_OP(name, getb, expr)                                     \
    NATIVE(name) {                                                       \
        Vec3 t{};                                                        \
        Vec3* a = reinterpret_cast<Vec3*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&t))); \
        auto b = getb;                                                   \
        vm.finish(f);                                                    \
        expr;                                                            \
        R_VEC(*a);                                                       \
    }
VEC_REF_OP(MultiplyEqual_VectorFloat, vm.get_float(f), *a = *a * b)
VEC_REF_OP(DivideEqual_VectorFloat, vm.get_float(f), { if (b == 0.f) vm.warn(f, "Divide by zero"); *a = *a * (1.f / b); })
VEC_REF_OP(AddEqual_VectorVector, get_vec(vm, f), *a = *a + b)
VEC_REF_OP(SubtractEqual_VectorVector, get_vec(vm, f), *a = *a - b)
VEC_REF_OP(MultiplyEqual_VectorVector, get_vec(vm, f), (*a = Vec3{a->x * b.x, a->y * b.y, a->z * b.z}))
NATIVE(VSize) { core_op::VSize(vm, f, r); }
NATIVE(VSizeSq) { Vec3 a = get_vec(vm, f); vm.finish(f); R_FLOAT(dot(a, a)); }
NATIVE(Normal) { Vec3 a = get_vec(vm, f); vm.finish(f); R_VEC(safe_normal(a)); }
NATIVE(VRand) {
    vm.finish(f);
    Vec3 v;
    float sq;
    do {
        v = {frand() * 2.f - 1.f, frand() * 2.f - 1.f, frand() * 2.f - 1.f};
        sq = dot(v, v);
    } while (sq > 1.f || sq < 1e-8f);
    R_VEC(v * (1.f / detmath::sqrt(sq)));
}
NATIVE(MirrorVectorByNormal) {
    Vec3 a = get_vec(vm, f), b = get_vec(vm, f);
    vm.finish(f);
    b = safe_normal(b);
    R_VEC(a - b * (2.f * dot(b, a)));
}
NATIVE(ProjectOnTo) {
    Vec3 a = get_vec(vm, f), b = get_vec(vm, f);
    vm.finish(f);
    float bb = dot(b, b);
    R_VEC(bb != 0.f ? b * (dot(a, b) / bb) : (Vec3{0, 0, 0}));
}
NATIVE(IsZero) { Vec3 a = get_vec(vm, f); vm.finish(f); R_BOOL(a.x == 0.f && a.y == 0.f && a.z == 0.f); }
NATIVE(LessLess_VectorRotator) { Vec3 a = get_vec(vm, f); Rot3 b = get_rot(vm, f); vm.finish(f); R_VEC(transform_normal(b, a, true)); }
NATIVE(GreaterGreater_VectorRotator) { Vec3 a = get_vec(vm, f); Rot3 b = get_rot(vm, f); vm.finish(f); R_VEC(transform_normal(b, a, false)); }
void axes(Vm& vm, Frame& f, bool un) {
    Rot3 a = get_rot(vm, f);
    Vec3 tx{}, ty{}, tz{};
    Vec3* x = reinterpret_cast<Vec3*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&tx)));
    Vec3* y = reinterpret_cast<Vec3*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&ty)));
    Vec3* z = reinterpret_cast<Vec3*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&tz)));
    vm.finish(f);
    float X[3], Y[3], Z[3];
    rot_axes(a.pitch, a.yaw, a.roll, X, Y, Z);
    if (un) {
        *x = {X[0], Y[0], Z[0]};
        *y = {X[1], Y[1], Z[1]};
        *z = {X[2], Y[2], Z[2]};
    } else {
        *x = {X[0], X[1], X[2]};
        *y = {Y[0], Y[1], Y[2]};
        *z = {Z[0], Z[1], Z[2]};
    }
}
NATIVE(GetAxes) { axes(vm, f, false); }
NATIVE(GetUnAxes) { axes(vm, f, true); }

// ---- rotator / quat ----------------------------------------------------------
NATIVE(EqualEqual_RotatorRotator) {
    Rot3 a = get_rot(vm, f), b = get_rot(vm, f);
    vm.finish(f);
    R_BOOL(a.pitch == b.pitch && a.yaw == b.yaw && a.roll == b.roll);
}
NATIVE(NotEqual_RotatorRotator) {
    Rot3 a = get_rot(vm, f), b = get_rot(vm, f);
    vm.finish(f);
    R_BOOL(a.pitch != b.pitch || a.yaw != b.yaw || a.roll != b.roll);
}
NATIVE(Multiply_RotatorFloat) { Rot3 a = get_rot(vm, f); float b = vm.get_float(f); vm.finish(f); R_ROT(rot_scale(a, b)); }
NATIVE(Multiply_FloatRotator) { float a = vm.get_float(f); Rot3 b = get_rot(vm, f); vm.finish(f); R_ROT(rot_scale(b, a)); }
NATIVE(Divide_RotatorFloat) {
    Rot3 a = get_rot(vm, f);
    float b = vm.get_float(f);
    vm.finish(f);
    if (b == 0.f) vm.warn(f, "Divide by zero");
    R_ROT(rot_scale(a, 1.f / b));
}
NATIVE(Add_RotatorRotator) {
    Rot3 a = get_rot(vm, f), b = get_rot(vm, f);
    vm.finish(f);
    R_ROT((Rot3{a.pitch + b.pitch, a.yaw + b.yaw, a.roll + b.roll}));
}
NATIVE(Subtract_RotatorRotator) {
    Rot3 a = get_rot(vm, f), b = get_rot(vm, f);
    vm.finish(f);
    R_ROT((Rot3{a.pitch - b.pitch, a.yaw - b.yaw, a.roll - b.roll}));
}
#define ROT_REF_OP(name, getb, expr)                                     \
    NATIVE(name) {                                                       \
        Rot3 t{};                                                        \
        Rot3* a = reinterpret_cast<Rot3*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&t))); \
        auto b = getb;                                                   \
        vm.finish(f);                                                    \
        expr;                                                            \
        R_ROT(*a);                                                       \
    }
ROT_REF_OP(MultiplyEqual_RotatorFloat, vm.get_float(f), *a = rot_scale(*a, b))
ROT_REF_OP(DivideEqual_RotatorFloat, vm.get_float(f), *a = rot_scale(*a, 1.f / b))
ROT_REF_OP(AddEqual_RotatorRotator, get_rot(vm, f), (*a = Rot3{a->pitch + b.pitch, a->yaw + b.yaw, a->roll + b.roll}))
ROT_REF_OP(SubtractEqual_RotatorRotator, get_rot(vm, f), (*a = Rot3{a->pitch - b.pitch, a->yaw - b.yaw, a->roll - b.roll}))
NATIVE(RotRand) {
    bool roll = vm.get_bool(f);
    vm.finish(f);
    Rot3 o;
    o.yaw = rand_helper(65536);
    o.pitch = rand_helper(65536);
    o.roll = roll ? rand_helper(65536) : 0;
    R_ROT(o);
}
struct Quat4 { float x, y, z, w; };
NATIVE(Add_QuatQuat) {
    Quat4 a{}, b{};
    vm.get_struct(f, &a, sizeof a);
    vm.get_struct(f, &b, sizeof b);
    vm.finish(f);
    Quat4 o{a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w};
    if (r) std::memcpy(r, &o, sizeof o);
}
NATIVE(Subtract_QuatQuat) {
    Quat4 a{}, b{};
    vm.get_struct(f, &a, sizeof a);
    vm.get_struct(f, &b, sizeof b);
    vm.finish(f);
    Quat4 o{a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w};
    if (r) std::memcpy(r, &o, sizeof o);
}

// ---- strings -------------------------------------------------------------
#define STR_CMP(name, expr) NATIVE(name) { std::string a = vm.get_str(f), b = vm.get_str(f); vm.finish(f); R_BOOL(expr); }
STR_CMP(Less_StrStr, a < b)
STR_CMP(Greater_StrStr, a > b)
STR_CMP(LessEqual_StrStr, a <= b)
STR_CMP(GreaterEqual_StrStr, a >= b)
STR_CMP(EqualEqual_StrStr, a == b)
STR_CMP(NotEqual_StrStr, a != b)
STR_CMP(ComplementEqual_StrStr, upper(a) == upper(b))
NATIVE(Concat_StrStr) { std::string a = vm.get_str(f), b = vm.get_str(f); vm.finish(f); R_STR(a + b); }
NATIVE(At_StrStr) { std::string a = vm.get_str(f), b = vm.get_str(f); vm.finish(f); R_STR(a + " " + b); }
#define STR_REF_OP(name, expr)                                           \
    NATIVE(name) {                                                       \
        ScriptArray t;                                                   \
        auto* a = reinterpret_cast<ScriptArray*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&t))); \
        std::string b = vm.get_str(f);                                   \
        vm.finish(f);                                                    \
        std::string av = str_get(*a);                                    \
        expr;                                                            \
        array_free(t);                                                   \
    }
STR_REF_OP(ConcatEqual_StrStr, { av += b; str_set(*a, av); R_STR(av); })
STR_REF_OP(AtEqual_StrStr, { av += " " + b; str_set(*a, av); R_STR(av); })
STR_REF_OP(SubtractEqual_StrStr, {
    std::string out;
    if (!b.empty()) {
        for (int32_t p = finstr(av, b); p != -1; p = finstr(av, b)) {
            out += fleft(av, p);
            av = fmid(av, p + int32_t(b.size()), INT32_MAX);
        }
    }
    out += av;
    str_set(*a, out);
    R_STR(out);
})
NATIVE(Len) { std::string a = vm.get_str(f); vm.finish(f); R_INT(int32_t(a.size())); }
NATIVE(InStr) {
    std::string s = vm.get_str(f), t = vm.get_str(f);
    bool from_right = vm.get_bool(f);
    bool ignore_case = vm.get_bool(f);
    int32_t start = vm.get_int(f);
    if (!vm.last_parm_given()) start = -1;
    vm.finish(f);
    R_INT(finstr(s, t, from_right, ignore_case, start));
}
NATIVE(Mid) {
    std::string s = vm.get_str(f);
    int32_t i = vm.get_int(f);
    int32_t c = vm.get_int(f);
    if (!vm.last_parm_given()) c = INT32_MAX;
    vm.finish(f);
    R_STR(fmid(s, i, c));
}
NATIVE(Left) { std::string s = vm.get_str(f); int32_t n = vm.get_int(f); vm.finish(f); R_STR(fleft(s, n)); }
NATIVE(Right) { std::string s = vm.get_str(f); int32_t n = vm.get_int(f); vm.finish(f); R_STR(fright(s, n)); }
NATIVE(Caps) { std::string s = vm.get_str(f); vm.finish(f); R_STR(upper(s)); }
NATIVE(Locs) { std::string s = vm.get_str(f); vm.finish(f); R_STR(lower(s)); }
NATIVE(Chr) { int32_t i = vm.get_int(f); vm.finish(f); R_STR(i > 0 && i < 256 ? std::string(1, char(i)) : std::string()); }
NATIVE(Asc) { std::string s = vm.get_str(f); vm.finish(f); R_INT(s.empty() ? 0 : int32_t(uint8_t(s[0]))); }
NATIVE(Repl) {
    std::string src = vm.get_str(f), match = vm.get_str(f), with = vm.get_str(f);
    bool cs = vm.get_bool(f);
    vm.finish(f);
    std::string out;
    if (!match.empty()) {
        for (int32_t i = finstr(src, match, false, !cs); i != -1; i = finstr(src, match, false, !cs)) {
            out += fleft(src, i) + with;
            src = fmid(src, i + int32_t(match.size()), INT32_MAX);
        }
    }
    out += src;
    R_STR(out);
}

// ---- objects, names, classes, states ----------------------------------------
NATIVE(EqualEqual_ObjectObject) { core_op::EqualEqual_ObjectObject(vm, f, r); }
NATIVE(NotEqual_ObjectObject) { core_op::NotEqual_ObjectObject(vm, f, r); }
NATIVE(EqualEqual_NameName) { Name a = vm.get_name(f), b = vm.get_name(f); vm.finish(f); R_BOOL(a == b); }
NATIVE(NotEqual_NameName) { Name a = vm.get_name(f), b = vm.get_name(f); vm.finish(f); R_BOOL(a != b); }
NATIVE(IsA) {
    Name n = vm.get_name(f);
    vm.finish(f);
    bool is = false;
    for (Class* c = self ? self->cls : nullptr; c && !is; c = c->super_class()) is = c->name == n;
    R_BOOL(is);
}
NATIVE(ClassIsChildOf) {
    Object* a = vm.get_object(f);
    Object* b = vm.get_object(f);
    vm.finish(f);
    bool is = false;
    if (a && b && a->kind == ObjKind::Class)
        for (Class* c = static_cast<Class*>(a); c && !is; c = c->super_class()) is = c == b;
    R_BOOL(is);
}
NATIVE(GotoState) {
    // P_GET_NAME_OPTX(S, CurrentStateName): an omitted state means the current one.
    Name state = vm.get_name(f);
    if (!vm.last_parm_given()) {
        State* cur = vm.state_of(self).state;
        state = cur ? cur->name : Name{};
    }
    Name label = vm.get_name(f);
    bool force = vm.get_bool(f);
    bool keep = vm.get_bool(f);
    vm.finish(f);
    vm.goto_state(self, state, label, force, keep);
}
NATIVE(IsInState) {
    Name n = vm.get_name(f);
    bool test_stack = vm.get_bool(f);
    vm.finish(f);
    const StateFrame* sf = vm.current_state_frame(self);
    if (sf && test_stack)
        for (const PushedState& e : sf->stack)
            if (e.state && e.state->name == n) { R_BOOL(true); return; }
    bool in = false;
    for (Struct* s = sf ? sf->state : nullptr; s && !in; s = s->super) in = s->name == n;
    R_BOOL(in);
}
NATIVE(GetStateName) {
    vm.finish(f);
    const StateFrame* sf = vm.current_state_frame(self);
    const State* s = sf ? sf->state : nullptr;
    if (r) put_name(r, s ? s->name : Name{});
}
NATIVE(Enable) {
    Name n = vm.get_name(f);
    vm.finish(f);
    vm.set_lifecycle_probe(self, n, true);
    vm.log().push_back("Enable " + names().str(n) + " on " + (self ? self->path() : "None"));
}
NATIVE(Disable) {
    Name n = vm.get_name(f);
    vm.finish(f);
    vm.set_lifecycle_probe(self, n, false);
    vm.log().push_back("Disable " + names().str(n) + " on " + (self ? self->path() : "None"));
}
NATIVE(LogInternal) {
    std::string s = vm.get_str(f);
    Name tag = vm.get_name(f);
    bool tagged = vm.last_parm_given();
    vm.finish(f);
    vm.log().push_back((tagged && !tag.none() ? names().str(tag) : std::string("ScriptLog")) + ": " + s);
}
NATIVE(WarnInternal) {
    std::string s = vm.get_str(f);
    vm.finish(f);
    vm.log().push_back("ScriptWarning: " + s);
}

// ---- additional Core.Object natives referenced by the game -----------------
// Behaviour read from the game's recompiled bodies (SUB_* in
// docs/CORE_NATIVES.md); partial natives log every use.

// 4x4 row-major matrix, UE3 FMatrix: rows 0..2 are the axes, row 3 the
// translation (M[r][c] at m[r*4+c]).
struct Mat4 { float m[4][4]; };

void mat_from_rot(Mat4& out, Rot3 rot, Vec3 translation) {
    float X[3], Y[3], Z[3];
    rot_axes(rot.pitch, rot.yaw, rot.roll, X, Y, Z);
    for (int i = 0; i < 3; ++i) {
        out.m[0][i] = X[i];
        out.m[1][i] = Y[i];
        out.m[2][i] = Z[i];
    }
    out.m[0][3] = out.m[1][3] = out.m[2][3] = 0.f;
    out.m[3][0] = translation.x;
    out.m[3][1] = translation.y;
    out.m[3][2] = translation.z;
    out.m[3][3] = 1.f;
}

void mat_from_quat(Mat4& out, Quat4 q) {
    const float x = q.x, y = q.y, z = q.z, w = q.w;
    out.m[0][0] = 1.f - 2.f * (y * y + z * z);
    out.m[0][1] = 2.f * (x * y + w * z);
    out.m[0][2] = 2.f * (x * z - w * y);
    out.m[0][3] = 0.f;
    out.m[1][0] = 2.f * (x * y - w * z);
    out.m[1][1] = 1.f - 2.f * (x * x + z * z);
    out.m[1][2] = 2.f * (y * z + w * x);
    out.m[1][3] = 0.f;
    out.m[2][0] = 2.f * (x * z + w * y);
    out.m[2][1] = 2.f * (y * z - w * x);
    out.m[2][2] = 1.f - 2.f * (x * x + y * y);
    out.m[2][3] = 0.f;
    out.m[3][0] = out.m[3][1] = out.m[3][2] = 0.f;
    out.m[3][3] = 1.f;
}

float dot3(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// FRotator::GetNormalized(): each axis wrapped into [-32768, 32767].
Rot3 normalize_rot(Rot3 r) {
    auto wrap = [](int32_t v) {
        int32_t w = v & 0xFFFF;
        return w > 32767 ? w - 65536 : w;
    };
    return {wrap(r.pitch), wrap(r.yaw), wrap(r.roll)};
}

Mat4 get_mat(Vm& vm, Frame& f) { Mat4 m{}; vm.get_struct(f, &m, sizeof m); return m; }
Quat4 get_quat(Vm& vm, Frame& f) { Quat4 q{}; vm.get_struct(f, &q, sizeof q); return q; }

NATIVE(VSize2D) {
    Vec3 a = get_vec(vm, f);
    vm.finish(f);
    R_FLOAT(detmath::sqrt(a.x * a.x + a.y * a.y));
}
NATIVE(VSizeSq2D) {
    Vec3 a = get_vec(vm, f);
    vm.finish(f);
    R_FLOAT(a.x * a.x + a.y * a.y);
}
NATIVE(Acos) {
    float a = vm.get_float(f);
    vm.finish(f);
    R_FLOAT(detmath::acos(a < -1.f ? -1.f : (a > 1.f ? 1.f : a)));
}
NATIVE(Asin) {
    float a = vm.get_float(f);
    vm.finish(f);
    R_FLOAT(detmath::asin(a < -1.f ? -1.f : (a > 1.f ? 1.f : a)));
}
NATIVE(Atan2) {
    float a = vm.get_float(f), b = vm.get_float(f);
    vm.finish(f);
    R_FLOAT(detmath::atan2(a, b));
}
NATIVE(Normalize) {
    Rot3 a = get_rot(vm, f);
    vm.finish(f);
    R_ROT(normalize_rot(a));
}
NATIVE(NormalizeRotAxis) {
    int32_t a = vm.get_int(f);
    vm.finish(f);
    int32_t w = a & 0xFFFF;
    R_INT(w > 32767 ? w - 65536 : w);
}
NATIVE(VLerp) {
    Vec3 a = get_vec(vm, f), b = get_vec(vm, f);
    float t = vm.get_float(f);
    vm.finish(f);
    R_VEC(a + (b - a) * t);
}
NATIVE(RLerp) {
    Rot3 a = get_rot(vm, f), b = get_rot(vm, f);
    float alpha = vm.get_float(f);
    bool shortest = vm.get_bool(f);
    vm.finish(f);
    Rot3 d{b.pitch - a.pitch, b.yaw - a.yaw, b.roll - a.roll};
    if (shortest) d = normalize_rot(d);
    Rot3 o{a.pitch + ue_trunc(float(d.pitch) * alpha), a.yaw + ue_trunc(float(d.yaw) * alpha),
           a.roll + ue_trunc(float(d.roll) * alpha)};
    R_ROT(o);
}
NATIVE(FInterpTo) {
    float current = vm.get_float(f), target = vm.get_float(f);
    float dt = vm.get_float(f), speed = vm.get_float(f);
    vm.finish(f);
    if (dt == 0.f) { R_FLOAT(current); return; }
    const float dist = target - current;
    if (double(dist) * double(dist) < 1e-8) { R_FLOAT(target); return; }
    float alpha = dt * speed;
    if (alpha < 0.f) alpha = 0.f;
    if (alpha >= 1.f) alpha = 1.f;
    R_FLOAT(current + alpha * dist);
}
NATIVE(FInterpEaseInOut) {
    float a = vm.get_float(f), b = vm.get_float(f);
    float alpha = vm.get_float(f), exp = vm.get_float(f);
    vm.finish(f);
    float blend;
    if (alpha < 0.5f) blend = 0.5f * detmath::pow(2.f * alpha, exp);
    else blend = 1.f - 0.5f * detmath::pow(2.f * (1.f - alpha), exp);
    R_FLOAT(a + (b - a) * blend);
}
NATIVE(FCubicInterp) {
    float p0 = vm.get_float(f), t0 = vm.get_float(f), p1 = vm.get_float(f);
    float t1 = vm.get_float(f), a = vm.get_float(f);
    vm.finish(f);
    const float a2 = a * a, a3 = a2 * a;
    R_FLOAT((2.f * a3 - 3.f * a2 + 1.f) * p0 + (a3 - 2.f * a2 + a) * t0 +
            (-2.f * a3 + 3.f * a2) * p1 + (a3 - a2) * t1);
}
NATIVE(RInterpTo) {
    Rot3 current = get_rot(vm, f), target = get_rot(vm, f);
    float dt = vm.get_float(f), speed = vm.get_float(f);
    bool constant = vm.get_bool(f);
    vm.finish(f);
    if (dt == 0.f) { R_ROT(current); return; }
    if (current.pitch == target.pitch && current.yaw == target.yaw && current.roll == target.roll) {
        R_ROT(current);
        return;
    }
    if (!(speed > 0.f)) { R_ROT(target); return; }
    const float alpha = dt * speed;
    Rot3 d = normalize_rot(Rot3{target.pitch - current.pitch, target.yaw - current.yaw,
                                target.roll - current.roll});
    if (!constant) {
        float t = alpha < 0.f ? 0.f : (alpha < 1.f ? alpha : 1.f);
        int32_t dp = ue_trunc(float(d.pitch) * t);
        int32_t dy = ue_trunc(float(d.yaw) * t);
        int32_t dr = ue_trunc(float(d.roll) * t);
        if (((dp & 0xFFFF) | (dy & 0xFFFF) | (dr & 0xFFFF)) == 0) { R_ROT(target); return; }
        R_ROT(normalize_rot(Rot3{current.pitch + dp, current.yaw + dy, current.roll + dr}));
        return;
    }
    const int32_t step = ue_trunc(alpha);
    const int32_t lo = -step;
    auto clamp_axis = [&](int32_t v) {
        if (v < lo) return lo;
        if (v >= step) return step;
        return v;
    };
    R_ROT(normalize_rot(Rot3{current.pitch + clamp_axis(d.pitch),
                             current.yaw + clamp_axis(d.yaw),
                             current.roll + clamp_axis(d.roll)}));
}
NATIVE(QuatToRotator) {
    Quat4 q = get_quat(vm, f);
    vm.finish(f);
    Mat4 m;
    mat_from_quat(m, q);
    const float k = 65536.f / (2.f * 3.1415926535897932f);
    int32_t pitch = ue_round(detmath::atan2(m.m[0][2], detmath::sqrt(m.m[0][0] * m.m[0][0] +
                                                               m.m[0][1] * m.m[0][1])) * k);
    int32_t yaw = ue_round(detmath::atan2(m.m[0][1], m.m[0][0]) * k);
    Mat4 base;
    mat_from_rot(base, Rot3{pitch, yaw, 0}, Vec3{0, 0, 0});
    int32_t roll = ue_round(detmath::atan2(dot3(base.m[1], m.m[2]), dot3(base.m[1], m.m[1])) * k);
    R_ROT((Rot3{pitch, yaw, roll}));
}
NATIVE(QuatRotateVector) {
    Quat4 q = get_quat(vm, f);
    Vec3 v = get_vec(vm, f);
    vm.finish(f);
    // Assumes a unit quaternion, as the engine's FQuat::RotateVector does.
    float qv[3] = {q.x, q.y, q.z};
    float vv[3] = {v.x, v.y, v.z};
    float cross[3] = {q.y * v.z - q.z * v.y, q.z * v.x - q.x * v.z, q.x * v.y - q.y * v.x};
    float scale = q.w * q.w - dot3(qv, qv);
    float along = dot3(qv, vv);
    R_VEC((Vec3{scale * vv[0] + 2.f * along * qv[0] + 2.f * q.w * cross[0],
                scale * vv[1] + 2.f * along * qv[1] + 2.f * q.w * cross[1],
                scale * vv[2] + 2.f * along * qv[2] + 2.f * q.w * cross[2]}));
}
NATIVE(MakeRotationMatrix) {
    Rot3 rot = get_rot(vm, f);
    vm.finish(f);
    Mat4 m;
    mat_from_rot(m, rot, Vec3{0, 0, 0});
    if (r) std::memcpy(r, &m, sizeof m);
}
NATIVE(MakeRotationTranslationMatrix) {
    Vec3 translation = get_vec(vm, f);
    Rot3 rot = get_rot(vm, f);
    vm.finish(f);
    Mat4 m;
    mat_from_rot(m, rot, translation);
    if (r) std::memcpy(r, &m, sizeof m);
}
NATIVE(Multiply_MatrixMatrix) {
    Mat4 a = get_mat(vm, f), b = get_mat(vm, f);
    vm.finish(f);
    Mat4 o{};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            float s = 0.f;
            for (int k = 0; k < 4; ++k) s += a.m[i][k] * b.m[k][j];
            o.m[i][j] = s;
        }
    if (r) std::memcpy(r, &o, sizeof o);
}
NATIVE(TransformVector) {
    Mat4 tm = get_mat(vm, f);
    Vec3 a = get_vec(vm, f);
    vm.finish(f);
    R_VEC((Vec3{a.x * tm.m[0][0] + a.y * tm.m[1][0] + a.z * tm.m[2][0] + tm.m[3][0],
                a.x * tm.m[0][1] + a.y * tm.m[1][1] + a.z * tm.m[2][1] + tm.m[3][1],
                a.x * tm.m[0][2] + a.y * tm.m[1][2] + a.z * tm.m[2][2] + tm.m[3][2]}));
}
// GOG 41238: 01149bc0 / 01149d00 -> 0044a940 -> D3DXMatrixInverse.
Vec3 inverse_transform(const Mat4& tm, Vec3 a, float w) {
    PcMatrix in, back;
    static_assert(sizeof in.m == sizeof tm.m);
    std::memcpy(in.m, tm.m, sizeof in.m);
    // D3DX leaves the output unwritten on failure. Never expose stack data.
    if (!pc_inverse(in, &back)) return {};
    const auto column = [&](int j) {
        return a.x * back.m[0][j] + a.z * back.m[2][j] + a.y * back.m[1][j] + w * back.m[3][j];
    };
    return {column(0), column(1), column(2)};
}

NATIVE(InverseTransformVector) {
    const Mat4 tm = get_mat(vm, f);
    const Vec3 a = get_vec(vm, f);
    vm.finish(f);
    R_VEC(inverse_transform(tm, a, 1.f));
}
NATIVE(InverseTransformNormal) {
    const Mat4 tm = get_mat(vm, f);
    const Vec3 a = get_vec(vm, f);
    vm.finish(f);
    R_VEC(inverse_transform(tm, a, 0.f));
}
NATIVE(TransformVectorByRotation) {
    Rot3 rot = get_rot(vm, f);
    Vec3 a = get_vec(vm, f);
    bool inverse = vm.get_bool(f);
    vm.finish(f);
    Mat4 m;
    mat_from_rot(m, rot, Vec3{0, 0, 0});
    if (inverse)
        R_VEC((Vec3{a.x * m.m[0][0] + a.y * m.m[0][1] + a.z * m.m[0][2],
                    a.x * m.m[1][0] + a.y * m.m[1][1] + a.z * m.m[1][2],
                    a.x * m.m[2][0] + a.y * m.m[2][1] + a.z * m.m[2][2]}));
    else
        R_VEC((Vec3{a.x * m.m[0][0] + a.y * m.m[1][0] + a.z * m.m[2][0],
                    a.x * m.m[0][1] + a.y * m.m[1][1] + a.z * m.m[2][1],
                    a.x * m.m[0][2] + a.y * m.m[1][2] + a.z * m.m[2][2]}));
}
NATIVE(PointDistToLine) {
    Vec3 point = get_vec(vm, f);
    Vec3 line = get_vec(vm, f);
    Vec3 origin = get_vec(vm, f);
    Vec3 tmp{};
    Vec3* closest = reinterpret_cast<Vec3*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&tmp)));
    vm.finish(f);
    Vec3 d = point - origin;
    float len2 = dot(line, line);
    Vec3 dir{0, 0, 0};
    if (len2 == 1.f) dir = line;
    else if (len2 >= 1e-8f) dir = line * (1.f / detmath::sqrt(len2));
    float t = dot(d, dir);
    Vec3 c = origin + dir * t;
    *closest = c;
    R_FLOAT(detmath::sqrt(dot(point - c, point - c)));
}
NATIVE(GetFuncName) {
    vm.finish(f);
    Name n = f.node ? f.node->name : Name{};
    if (r) put_name(r, n);
}
NATIVE(PathName) {
    Object* o = vm.get_object(f);
    vm.finish(f);
    R_STR(o ? o->path() : std::string("None"));
}
NATIVE(GetEnum) {
    Object* e = vm.get_object(f);
    int32_t i = vm.get_int(f);
    vm.finish(f);
    Name n;
    if (e && e->kind == ObjKind::Enum) {
        const auto& values = static_cast<Enum*>(e)->values;
        if (i >= 0 && i < int32_t(values.size())) n = values[size_t(i)];
    }
    if (r) put_name(r, n);
}
NATIVE(ToHex) {
    int32_t a = vm.get_int(f);
    vm.finish(f);
    char buf[16];
    std::snprintf(buf, sizeof buf, "%08X", uint32_t(a));
    R_STR(std::string(buf));
}
NATIVE(ParseStringIntoArray) {
    std::string base = vm.get_str(f);
    ScriptArray tmp{};
    Property* prop = nullptr;
    auto* out = reinterpret_cast<ScriptArray*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&tmp), &prop));
    std::string delim = vm.get_str(f);
    bool cull = vm.get_bool(f);
    vm.finish(f);
    if (delim.empty()) delim = " ";
    std::vector<std::string> parts;
    size_t pos = 0;
    for (size_t at = base.find(delim); at != std::string::npos; at = base.find(delim, pos)) {
        parts.push_back(base.substr(pos, at - pos));
        pos = at + delim.size();
    }
    parts.push_back(base.substr(pos));
    if (cull)
        while (!parts.empty() && parts.back().empty()) parts.pop_back();
    Property* inner = prop ? prop_inner(prop) : nullptr;
    const int32_t es = inner ? prop_element_stride(inner) : int32_t(sizeof(ScriptArray));
    if (out) {
        if (inner)
            for (int32_t i = 0; i < out->num; ++i)
                prop_destroy_elem(inner, static_cast<uint8_t*>(out->data) + size_t(i) * size_t(es));
        out->num = 0;
        array_resize(*out, int32_t(parts.size()), es);
        for (size_t i = 0; i < parts.size() && int32_t(i) < out->num; ++i)
            str_set(*reinterpret_cast<ScriptArray*>(static_cast<uint8_t*>(out->data) + i * size_t(es)),
                    parts[i]);
    }
}
NATIVE(DynamicLoadObject) {
    std::string name = vm.get_str(f);
    Object* want = vm.get_object(f);
    bool may_fail = vm.get_bool(f);
    vm.finish(f);
    Object* o = vm.linker().find(name);
    if (o && want && want->kind == ObjKind::Class && !o->is_a(static_cast<Class*>(want))) o = nullptr;
    vm.log().push_back("DynamicLoadObject(" + name + (may_fail ? ", MayFail" : "") + ") -> " +
                       (o ? o->path() : std::string("None")) +
                       (o ? "" : " (on-demand package loading is not implemented)"));
    if (r) put_object(r, o);
}
NATIVE(FindObject) {
    std::string name = vm.get_str(f);
    Object* want = vm.get_object(f);
    vm.finish(f);
    Object* o = vm.linker().find(name);
    if (o && want && want->kind == ObjKind::Class && !o->is_a(static_cast<Class*>(want))) o = nullptr;
    vm.log().push_back("FindObject(" + name + ") -> " + (o ? o->path() : std::string("None")));
    if (r) put_object(r, o);
}
NATIVE(Localize) {
    std::string section = vm.get_str(f), key = vm.get_str(f), package = vm.get_str(f);
    vm.finish(f);
    // 010e41d0: a text that no file has is an empty one, not a mark for the player to read.
    const auto* db = vm.world ? vm.world->game_config() : nullptr;
    R_STR(db ? localize(*db, section, key, package) : std::string());
}
NATIVE(SaveConfig) {
    vm.finish(f);
    vm.log().push_back("SaveConfig(" + (self ? self->path() : std::string("None")) +
                       "): INI persistence is not implemented");
}
NATIVE(StaticSaveConfig) {
    vm.finish(f);
    vm.log().push_back("StaticSaveConfig(" +
                       (self && self->cls ? self->cls->path() : std::string("None")) +
                       "): INI persistence is not implemented");
}
NATIVE(ScriptTrace) {
    vm.finish(f);
    vm.log().push_back("ScriptTrace(" + (self ? self->path() : std::string("None")) +
                       "): script stack traces are not available");
}
NATIVE(IsPendingKill) {
    vm.finish(f);
    constexpr uint64_t kRFPendingKill = 0x0000000002000000ull;
    R_BOOL(self && (self->flags & kRFPendingKill) != 0);
}
NATIVE(IsUTracing) {
    vm.finish(f);
    vm.log().push_back("IsUTracing: UTracing is disabled in this build");
    R_BOOL(false);
}
NATIVE(SetUTracing) {
    vm.get_bool(f);
    vm.finish(f);
    vm.log().push_back("SetUTracing: UTracing is disabled in this build");
}
namespace {
bool same_interface(const ScriptInterface& a, const ScriptInterface& b) {
    if (a.object != b.object) return false;
    if (a.object) return true;
    return a.iface == b.iface;
}
}  // namespace
NATIVE(EqualEqual_InterfaceInterface) {
    ScriptInterface a{}, b{};
    vm.get_struct(f, &a, sizeof a);
    vm.get_struct(f, &b, sizeof b);
    vm.finish(f);
    R_BOOL(same_interface(a, b));
}
NATIVE(NotEqual_InterfaceInterface) {
    ScriptInterface a{}, b{};
    vm.get_struct(f, &a, sizeof a);
    vm.get_struct(f, &b, sizeof b);
    vm.finish(f);
    R_BOOL(!same_interface(a, b));
}
NATIVE(PushState) {
    Name state = vm.get_name(f);
    Name label = vm.get_name(f);
    vm.finish(f);
    vm.push_state(self, state, label);
}
NATIVE(PopState) {
    bool all = vm.get_bool(f);
    vm.finish(f);
    vm.pop_state(self, all);
}
NATIVE(DumpStateStack) {
    vm.finish(f);
    StateFrame& sf = vm.state_of(self);
    std::string out = "DumpStateStack(" + (self ? self->path() : std::string("None")) +
                      ") current state: " + (sf.state ? names().str(sf.state->name) : "None");
    for (size_t i = 0; i < sf.stack.size(); ++i)
        out += "\n  " + std::to_string(i) + " - " +
               (sf.stack[i].state ? names().str(sf.stack[i].state->name) : "None");
    vm.log().push_back(out);
}

}  // namespace

uint32_t core_natives_random_draw() {
    g_rng = g_rng * 1664525u + 1013904223u;
    return g_rng;
}

uint32_t core_natives_swap_random(uint32_t state) { return std::exchange(g_rng, state); }

uint32_t core_natives_crt_rand() {
    g_crt_rng = g_crt_rng * 214013u + 2531011u;
    return (g_crt_rng >> 16) & 32767u;
}

uint32_t core_natives_crt_state() { return g_crt_rng; }

uint32_t core_natives_projectile_rand() {
    g_projectile_rng = g_projectile_rng * 214013u + 2531011u;
    return (g_projectile_rng >> 16) & 32767u;
}

uint32_t core_natives_noise_rand() {
    g_noise_rng = g_noise_rng * 214013u + 2531011u;
    return (g_noise_rng >> 16) & 32767u;
}

void core_natives_seed(uint32_t seed) { g_rng = g_crt_rng = g_projectile_rng = g_noise_rng = seed; }

void Vm::register_core_natives(const std::string& owner) {
    if (lk_.profile() == GameProfile::MirrorsEdge) {
        bind_native(owner + ".InverseTransformVector", InverseTransformVector, CoreOp::None);
        bind_native(owner + ".InverseTransformNormal", InverseTransformNormal, CoreOp::None);
    }
    struct Entry { const char* name; NativeFn fn; CoreOp op; };
    static const Entry table[] = {
#define E(n) {#n, n, CoreOp::None}
#define H(n) {#n, n, CoreOp::n}
        H(Not_PreBool), E(EqualEqual_BoolBool), E(NotEqual_BoolBool), E(XorXor_BoolBool),
        H(AndAnd_BoolBool), H(OrOr_BoolBool),
        E(MultiplyEqual_ByteByte), E(DivideEqual_ByteByte), E(AddEqual_ByteByte),
        E(SubtractEqual_ByteByte), E(MultiplyEqual_ByteFloat), E(AddAdd_PreByte),
        E(SubtractSubtract_PreByte), E(AddAdd_Byte), E(SubtractSubtract_Byte),
        E(Multiply_IntInt), E(Add_IntInt), E(Subtract_IntInt), E(LessLess_IntInt),
        E(GreaterGreater_IntInt), E(GreaterGreaterGreater_IntInt), E(And_IntInt), E(Xor_IntInt),
        E(Or_IntInt), E(Min), E(Max), E(Less_IntInt), E(Greater_IntInt), E(LessEqual_IntInt),
        E(ClockwiseFrom_IntInt), E(GreaterEqual_IntInt), E(EqualEqual_IntInt), E(NotEqual_IntInt), E(Divide_IntInt),
        E(Percent_IntInt), E(Complement_PreInt), E(Subtract_PreInt), E(Rand), E(Clamp),
        E(MultiplyEqual_IntFloat), E(DivideEqual_IntFloat), E(AddEqual_IntInt),
        E(SubtractEqual_IntInt), E(AddAdd_PreInt), E(SubtractSubtract_PreInt), E(AddAdd_Int),
        E(SubtractSubtract_Int),
        E(MultiplyMultiply_FloatFloat), E(Multiply_FloatFloat), E(Add_FloatFloat),
        E(Subtract_FloatFloat), E(FMin), E(FMax), H(Less_FloatFloat), H(Greater_FloatFloat),
        H(LessEqual_FloatFloat), H(GreaterEqual_FloatFloat), E(EqualEqual_FloatFloat),
        E(NotEqual_FloatFloat), E(ComplementEqual_FloatFloat), E(Subtract_PreFloat), E(Abs),
        E(Sin), E(Cos), E(Tan), E(Atan), E(Exp), E(Loge), E(Sqrt), E(Square),
        E(Divide_FloatFloat), E(Percent_FloatFloat), E(FRand), E(Round), E(FClamp), E(Lerp),
        E(MultiplyEqual_FloatFloat), E(DivideEqual_FloatFloat), E(AddEqual_FloatFloat),
        E(SubtractEqual_FloatFloat),
        E(Subtract_PreVector), E(Multiply_VectorFloat), E(Multiply_FloatVector),
        E(Divide_VectorFloat), E(Add_VectorVector), E(Subtract_VectorVector),
        E(Multiply_VectorVector), E(EqualEqual_VectorVector), E(NotEqual_VectorVector),
        E(Dot_VectorVector), E(Cross_VectorVector), E(MultiplyEqual_VectorFloat),
        E(DivideEqual_VectorFloat), E(AddEqual_VectorVector), E(SubtractEqual_VectorVector),
        E(MultiplyEqual_VectorVector), H(VSize), E(VSizeSq), E(Normal), E(VRand),
        E(MirrorVectorByNormal), E(ProjectOnTo), E(IsZero), E(LessLess_VectorRotator),
        E(GreaterGreater_VectorRotator), E(GetAxes), E(GetUnAxes),
        E(EqualEqual_RotatorRotator), E(NotEqual_RotatorRotator), E(Multiply_RotatorFloat),
        E(Multiply_FloatRotator), E(Divide_RotatorFloat), E(Add_RotatorRotator),
        E(Subtract_RotatorRotator), E(MultiplyEqual_RotatorFloat), E(DivideEqual_RotatorFloat),
        E(AddEqual_RotatorRotator), E(SubtractEqual_RotatorRotator), E(RotRand),
        E(Add_QuatQuat), E(Subtract_QuatQuat),
        E(Less_StrStr), E(Greater_StrStr), E(LessEqual_StrStr), E(GreaterEqual_StrStr),
        E(EqualEqual_StrStr), E(NotEqual_StrStr), E(ComplementEqual_StrStr), E(Concat_StrStr),
        E(At_StrStr), E(ConcatEqual_StrStr), E(AtEqual_StrStr), E(SubtractEqual_StrStr), E(Len),
        E(InStr), E(Mid), E(Left), E(Right), E(Caps), E(Locs), E(Chr), E(Asc), E(Repl),
        H(EqualEqual_ObjectObject), H(NotEqual_ObjectObject), E(EqualEqual_NameName),
        E(NotEqual_NameName), E(IsA), E(ClassIsChildOf), E(GotoState), E(IsInState),
        E(GetStateName), E(Enable), E(Disable), E(LogInternal), E(WarnInternal),
        E(VSize2D), E(VSizeSq2D), E(Acos), E(Asin), E(Atan2), E(Normalize), E(NormalizeRotAxis),
        E(VLerp), E(RLerp), E(FInterpTo), E(FInterpEaseInOut), E(FCubicInterp), E(RInterpTo),
        E(QuatToRotator), E(QuatRotateVector), E(MakeRotationMatrix),
        E(MakeRotationTranslationMatrix), E(Multiply_MatrixMatrix), E(TransformVector),
        E(TransformVectorByRotation), E(PointDistToLine), E(GetFuncName), E(PathName),
        E(GetEnum), E(ToHex), E(ParseStringIntoArray), E(DynamicLoadObject), E(FindObject),
        E(Localize), E(SaveConfig), E(StaticSaveConfig), E(ScriptTrace), E(IsPendingKill),
        E(IsUTracing), E(SetUTracing), E(EqualEqual_InterfaceInterface),
        E(NotEqual_InterfaceInterface), E(PushState), E(PopState), E(DumpStateStack),
#undef H
#undef E
    };
    for (const auto& e : table) {
        const std::string path = owner + "." + e.name;
        if (!bind_native(path, e.fn, e.op)) {
            log_.push_back(std::string("core native not found in packages: ") + e.name);
        } else if (owner == "Core.Object") {
            auto* fn = static_cast<Function*>(lk_.find(path, "Function"));
            if (fn->inative && fn->inative < core_native_indices_.size())
                core_native_indices_.set(fn->inative);
            if (std::strcmp(e.name, "Acos") == 0) core_acos_ = fn;
        }
    }
}

}  // namespace amr
